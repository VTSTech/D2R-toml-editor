#include "sourcemap.h"

#include "util.h"

#include <stdlib.h>
#include <string.h>

/* One [[array-of-tables]] seen so far: how many elements it has. */
typedef struct {
	char *path; /* dotted path without the index, e.g. "player-count.hotkeys" */
	size_t count;
} AotCounter;

typedef struct {
	const char *text;
	size_t len;
	size_t pos;
	int line;
	StrBuf table; /* current table path, "" at the top of the file */
	AotCounter *aots;
	size_t aot_count;
	SourceMap *map;
	/* comment lines seen since the last assignment or header (the block
	 * above the next thing), text range [block_start, block_end) */
	size_t block_start;
	size_t block_end;
	int block_open;
	char *header_comment; /* comment of the current table header, or NULL */
} Scanner;

static int is_bare_key_char(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static void skip_ws(Scanner *s)
{
	while (s->pos < s->len && (s->text[s->pos] == ' ' || s->text[s->pos] == '\t'))
		s->pos++;
}

/* Leaves pos on the '\n' that ends the line (or at the end of the text). */
static void skip_to_eol(Scanner *s)
{
	while (s->pos < s->len && s->text[s->pos] != '\n')
		s->pos++;
}

/* Skips a quoted string (single- or multi-line, basic or literal). Leaves
 * pos just past the closing quote, or on the newline of an unterminated
 * single-line string. */
static void skip_string(Scanner *s)
{
	char quote = s->text[s->pos];
	int multiline = (s->pos + 2 < s->len && s->text[s->pos + 1] == quote &&
	                 s->text[s->pos + 2] == quote);
	s->pos += multiline ? 3 : 1;

	while (s->pos < s->len) {
		char c = s->text[s->pos];
		if (!multiline) {
			if (quote == '"' && c == '\\' && s->pos + 1 < s->len) {
				/* escaped character or line-ending backslash */
				s->pos += 2;
				if (s->text[s->pos - 1] == '\n')
					s->line++;
				continue;
			}
			if (c == quote) {
				s->pos++;
				return;
			}
			if (c == '\n')
				return;
		} else if (c == quote && s->pos + 2 < s->len &&
		           s->text[s->pos + 1] == quote && s->text[s->pos + 2] == quote) {
			s->pos += 3;
			return;
		}
		if (c == '\n')
			s->line++;
		s->pos++;
	}
}

/* Locates the end of the value starting at pos (array, inline table,
 * string or bare scalar) and reports it as [start, end). */
static void scan_value(Scanner *s, size_t *start, size_t *end)
{
	*start = s->pos;
	char c = s->text[s->pos];

	if (c == '"' || c == '\'') {
		skip_string(s);
	} else if (c == '[' || c == '{') {
		int square = 0, curly = 0;
		while (s->pos < s->len) {
			char d = s->text[s->pos];
			if (d == '"' || d == '\'') {
				skip_string(s);
				continue;
			}
			if (d == '#') {
				skip_to_eol(s);
				continue;
			}
			s->pos++;
			if (d == '[')
				square++;
			else if (d == ']')
				square--;
			else if (d == '{')
				curly++;
			else if (d == '}')
				curly--;
			else if (d == '\n')
				s->line++;
			if (square <= 0 && curly <= 0)
				break;
		}
	} else {
		while (s->pos < s->len) {
			char d = s->text[s->pos];
			if (d == '\n' || d == '\r' || d == ',' || d == ']' || d == '}' ||
			    d == '#' || d == ' ' || d == '\t')
				break;
			s->pos++;
		}
	}
	*end = s->pos;
}

/* Reads one key part (bare or quoted) and appends it to out. Returns 0, or
 * -1 when the text at pos does not start a key. */
static int scan_key_part(Scanner *s, StrBuf *out)
{
	if (s->pos >= s->len)
		return -1;
	char c = s->text[s->pos];

	if (c == '"' || c == '\'') {
		/* Quoted keys are kept as written (escape sequences included). */
		size_t start = ++s->pos;
		while (s->pos < s->len && s->text[s->pos] != c && s->text[s->pos] != '\n') {
			if (c == '"' && s->text[s->pos] == '\\' && s->pos + 1 < s->len)
				s->pos++;
			s->pos++;
		}
		strbuf_append_n(out, s->text + start, s->pos - start);
		if (s->pos < s->len && s->text[s->pos] == c)
			s->pos++;
		return 0;
	}

	if (!is_bare_key_char(c))
		return -1;
	size_t start = s->pos;
	while (s->pos < s->len && is_bare_key_char(s->text[s->pos]))
		s->pos++;
	strbuf_append_n(out, s->text + start, s->pos - start);
	return 0;
}

/* Reads a bare or quoted key, or a dotted key, into out. */
static int scan_key_path(Scanner *s, StrBuf *out)
{
	if (scan_key_part(s, out) != 0)
		return -1;
	for (;;) {
		skip_ws(s);
		if (s->pos >= s->len || s->text[s->pos] != '.')
			return 0;
		s->pos++;
		skip_ws(s);
		strbuf_append_char(out, '.');
		if (scan_key_part(s, out) != 0)
			return -1;
	}
}

static AotCounter *aot_find(Scanner *s, const char *path)
{
	for (size_t i = 0; i < s->aot_count; i++) {
		if (strcmp(s->aots[i].path, path) == 0)
			return &s->aots[i];
	}
	return NULL;
}

static AotCounter *aot_get(Scanner *s, const char *path)
{
	AotCounter *a = aot_find(s, path);
	if (!a) {
		s->aots = xrealloc(s->aots, (s->aot_count + 1) * sizeof *s->aots);
		a = &s->aots[s->aot_count++];
		a->path = xstrdup(path);
		a->count = 0;
	}
	return a;
}

/* Resolves a [table] or [[array-of-tables]] header into the current table
 * path. A component that names an array-of-tables resolves to its last
 * element ("a" -> "a[0]"), so [a.b] after [[a]] lands inside that element
 * like TOML requires. An array header opens a new element. */
static void set_current_table(Scanner *s, const char *header, int is_array)
{
	StrBuf prefix, resolved;
	strbuf_init(&prefix);
	strbuf_init(&resolved);

	const char *p = header;
	while (*p) {
		const char *dot = strchr(p, '.');
		size_t n = dot ? (size_t)(dot - p) : strlen(p);
		int last = (dot == NULL);

		if (prefix.len)
			strbuf_append_char(&prefix, '.');
		strbuf_append_n(&prefix, p, n);

		if (resolved.len)
			strbuf_append_char(&resolved, '.');
		strbuf_append_n(&resolved, p, n);
		/* Only the components before the last can name an array; the
		 * last component of [[a.b]] is the array "b" itself. */
		AotCounter *a = (is_array && last) ? NULL : aot_find(s, prefix.data);
		if (a && a->count > 0)
			strbuf_appendf(&resolved, "[%lu]", (unsigned long)(a->count - 1));

		if (last)
			break;
		p = dot + 1;
	}

	if (is_array) {
		AotCounter *a = aot_get(s, resolved.data);
		strbuf_appendf(&resolved, "[%lu]", (unsigned long)a->count);
		a->count++;
	}

	strbuf_free(&s->table);
	s->table = resolved;
	strbuf_free(&prefix);
}

/* ------------------------------------------------------------- comments */

/* The block of comment lines above the next assignment or header, as
 * written without the leading "#" (and the one space after it). NULL
 * when the block is empty. */
static char *block_text(const Scanner *s)
{
	if (!s->block_open || s->block_end <= s->block_start)
		return NULL;

	StrBuf out;
	strbuf_init(&out);
	size_t p = s->block_start;
	while (p < s->block_end) {
		size_t eol = p;
		while (eol < s->block_end && s->text[eol] != '\n')
			eol++;
		if (eol > p && s->text[eol - 1] == '\r')
			eol--; /* CRLF files */

		size_t q = p;
		while (q < eol && (s->text[q] == ' ' || s->text[q] == '\t'))
			q++;
		if (q < eol && s->text[q] == '#') {
			q++;
			if (q < eol && s->text[q] == ' ')
				q++;
			strbuf_append_n(&out, s->text + q, eol - q);
		}
		/* a blank line inside the block stays an empty line */
		size_t next = eol;
		while (next < s->block_end && (s->text[next] == '\n' || s->text[next] == '\r'))
			next++;
		if (next < s->block_end)
			strbuf_append(&out, "\r\n");
		p = next;
	}

	if (out.len == 0) {
		strbuf_free(&out);
		return NULL;
	}
	return out.data;
}

/* A comment on the current line after pos (the value or header just
 * parsed), without the leading "#". NULL when there is none. */
static char *trailing_text(Scanner *s)
{
	skip_ws(s);
	if (s->pos >= s->len || s->text[s->pos] != '#')
		return NULL;
	size_t start = ++s->pos;
	if (start < s->len && s->text[start] == ' ')
		start++;
	size_t end = start;
	while (end < s->len && s->text[end] != '\n' && s->text[end] != '\r')
		end++;
	return xstrndup(s->text + start, end - start);
}

/* block and trailing (either may be NULL) as one text; frees both. */
static char *join_comment(char *block, char *trailing)
{
	if (!block && !trailing)
		return NULL;
	if (!block)
		return trailing;
	if (!trailing)
		return block;
	StrBuf out;
	strbuf_init(&out);
	strbuf_append(&out, block);
	strbuf_append(&out, "\r\n");
	strbuf_append(&out, trailing);
	free(block);
	free(trailing);
	return out.data;
}

/* The comment for the thing just parsed: the pending block plus a
 * trailing comment on this line. Resets the block. NULL when none. */
static char *take_comment(Scanner *s)
{
	char *text = join_comment(block_text(s), trailing_text(s));
	s->block_open = 0;
	return text;
}

/* Takes ownership of comment (may be NULL). */
static void add_entry(Scanner *s, const char *path, char *comment, size_t start, size_t end,
                      int line)
{
	s->map->entries = xrealloc(s->map->entries, (s->map->count + 1) * sizeof *s->map->entries);
	SourceEntry *e = &s->map->entries[s->map->count++];
	e->path = xstrdup(path);
	e->raw_value = xstrndup(s->text + start, end - start);
	e->comment = comment;
	e->start = start;
	e->end = end;
	e->line = line;
}

int sourcemap_build(const char *text, size_t len, SourceMap *map)
{
	map->entries = NULL;
	map->count = 0;

	Scanner s;
	memset(&s, 0, sizeof s);
	s.text = text;
	s.len = len;
	s.line = 1;
	s.map = map;
	strbuf_init(&s.table);

	/* UTF-8 byte order mark */
	if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
	    (unsigned char)text[2] == 0xBF)
		s.pos = 3;

	while (s.pos < s.len) {
		skip_ws(&s);
		if (s.pos >= s.len)
			break;
		char c = s.text[s.pos];

		if (c == '\r') {
			s.pos++;
			continue;
		}
		if (c == '\n') {
			s.line++;
			s.pos++;
			continue;
		}
		if (c == '#') {
			/* a comment line: opens or extends the pending block */
			if (!s.block_open) {
				s.block_start = s.pos;
				s.block_open = 1;
			}
			skip_to_eol(&s);
			s.block_end = s.pos;
			continue;
		}

		if (c == '[') {
			/* [table] or [[array-of-tables]] */
			s.pos++;
			int is_array = (s.pos < s.len && s.text[s.pos] == '[');
			if (is_array)
				s.pos++;

			StrBuf header;
			strbuf_init(&header);
			skip_ws(&s);
			int ok = scan_key_path(&s, &header) == 0;
			skip_ws(&s);
			if (ok && s.pos < s.len && s.text[s.pos] == ']') {
				s.pos++;
				if (is_array) {
					if (s.pos < s.len && s.text[s.pos] == ']')
						s.pos++;
					else
						ok = 0;
				}
			} else {
				ok = 0;
			}
			if (ok)
				set_current_table(&s, header.data, is_array);
			strbuf_free(&header);
			/* the block above the header is the table's comment; its
			 * keys fall back to it when they have none of their own */
			free(s.header_comment);
			s.header_comment = ok ? take_comment(&s) : NULL;
			if (!ok)
				s.block_open = 0;
			skip_to_eol(&s);
			continue;
		}

		/* key = value */
		StrBuf key;
		strbuf_init(&key);
		int line = s.line;
		int ok = scan_key_path(&s, &key) == 0;
		skip_ws(&s);
		if (!ok || s.pos >= s.len || s.text[s.pos] != '=') {
			strbuf_free(&key);
			s.block_open = 0;
			skip_to_eol(&s);
			continue;
		}
		s.pos++;
		skip_ws(&s);
		if (s.pos >= s.len) {
			strbuf_free(&key);
			continue;
		}

		size_t start, end;
		scan_value(&s, &start, &end);
		char *comment = take_comment(&s); /* block above + trailing */
		skip_to_eol(&s);
		if (!comment && s.header_comment)
			comment = xstrdup(s.header_comment);

		StrBuf path;
		strbuf_init(&path);
		if (s.table.len) {
			strbuf_append(&path, s.table.data);
			strbuf_append_char(&path, '.');
		}
		strbuf_append(&path, key.data);
		add_entry(&s, path.data, comment, start, end, line);
		strbuf_free(&path);
		strbuf_free(&key);
	}

	for (size_t i = 0; i < s.aot_count; i++)
		free(s.aots[i].path);
	free(s.aots);
	free(s.header_comment);
	strbuf_free(&s.table);
	return 0;
}

const SourceEntry *sourcemap_find(const SourceMap *map, const char *path)
{
	for (size_t i = 0; i < map->count; i++) {
		if (strcmp(map->entries[i].path, path) == 0)
			return &map->entries[i];
	}
	return NULL;
}

void sourcemap_free(SourceMap *map)
{
	for (size_t i = 0; i < map->count; i++) {
		free(map->entries[i].path);
		free(map->entries[i].raw_value);
		free(map->entries[i].comment);
	}
	free(map->entries);
	map->entries = NULL;
	map->count = 0;
}
