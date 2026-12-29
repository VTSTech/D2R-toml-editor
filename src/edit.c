#include "edit.h"

#include "model.h"
#include "util.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------ string value helpers */

static int hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* Appends one code point as UTF-8. Returns 0, or -1 when it is not a
 * scalar value (surrogate or out of range). */
static int append_utf8(StrBuf *out, uint32_t cp)
{
	if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
		return -1;
	if (cp < 0x80) {
		strbuf_append_char(out, (char)cp);
	} else if (cp < 0x800) {
		strbuf_append_char(out, (char)(0xC0 | (cp >> 6)));
		strbuf_append_char(out, (char)(0x80 | (cp & 0x3F)));
	} else if (cp < 0x10000) {
		strbuf_append_char(out, (char)(0xE0 | (cp >> 12)));
		strbuf_append_char(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
		strbuf_append_char(out, (char)(0x80 | (cp & 0x3F)));
	} else {
		strbuf_append_char(out, (char)(0xF0 | (cp >> 18)));
		strbuf_append_char(out, (char)(0x80 | ((cp >> 12) & 0x3F)));
		strbuf_append_char(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
		strbuf_append_char(out, (char)(0x80 | (cp & 0x3F)));
	}
	return 0;
}

char *edit_decode_basic_string(const char *raw)
{
	size_t n = strlen(raw);
	if (n < 2 || raw[0] != '"' || raw[n - 1] != '"')
		return NULL;
	if (n >= 6 && strncmp(raw, "\"\"\"", 3) == 0)
		return NULL; /* multi-line */

	StrBuf out;
	strbuf_init(&out);
	const char *p = raw + 1;
	const char *end = raw + n - 1;
	while (p < end) {
		char c = *p;
		if (c != '\\') {
			if (c == '\n' || c == '\r')
				goto bad; /* single-line only */
			strbuf_append_char(&out, c);
			p++;
			continue;
		}
		p++;
		if (p >= end)
			goto bad;
		switch (*p) {
		case 'b':
			strbuf_append_char(&out, '\b');
			p++;
			break;
		case 't':
			strbuf_append_char(&out, '\t');
			p++;
			break;
		case 'n':
			strbuf_append_char(&out, '\n');
			p++;
			break;
		case 'f':
			strbuf_append_char(&out, '\f');
			p++;
			break;
		case 'r':
			strbuf_append_char(&out, '\r');
			p++;
			break;
		case '"':
			strbuf_append_char(&out, '"');
			p++;
			break;
		case '\\':
			strbuf_append_char(&out, '\\');
			p++;
			break;
		case 'u':
		case 'U': {
			int digits = (*p == 'u') ? 4 : 8;
			p++;
			if (end - p < digits)
				goto bad;
			uint32_t cp = 0;
			for (int i = 0; i < digits; i++) {
				int v = hex_value(p[i]);
				if (v < 0)
					goto bad;
				cp = cp * 16 + (uint32_t)v;
			}
			if (append_utf8(&out, cp) != 0)
				goto bad;
			p += digits;
			break;
		}
		default:
			goto bad;
		}
	}
	return out.data ? out.data : xstrdup("");
bad:
	strbuf_free(&out);
	return NULL;
}

char *edit_encode_basic_string(const char *content)
{
	StrBuf out;
	strbuf_init(&out);
	strbuf_append_char(&out, '"');
	for (const unsigned char *p = (const unsigned char *)content; *p; p++) {
		switch (*p) {
		case '"':
			strbuf_append(&out, "\\\"");
			break;
		case '\\':
			strbuf_append(&out, "\\\\");
			break;
		case '\b':
			strbuf_append(&out, "\\b");
			break;
		case '\t':
			strbuf_append(&out, "\\t");
			break;
		case '\n':
			strbuf_append(&out, "\\n");
			break;
		case '\f':
			strbuf_append(&out, "\\f");
			break;
		case '\r':
			strbuf_append(&out, "\\r");
			break;
		default:
			if (*p < 0x20 || *p == 0x7F)
				strbuf_appendf(&out, "\\u%04X", (unsigned)*p);
			else
				strbuf_append_char(&out, (char)*p);
			break;
		}
	}
	strbuf_append_char(&out, '"');
	return out.data ? out.data : xstrdup("");
}

int edit_validate(const char *text, size_t len, char **err)
{
	TomlTable *table = model_parse_text(text, len, err);
	if (!table)
		return EDIT_INVALID;
	toml_table_free(table);
	return EDIT_OK;
}

int edit_apply(const char *text, size_t len, const SourceMap *map, const char *path,
               const char *new_literal, char **out_text, size_t *out_len, char **err)
{
	if (err)
		*err = NULL;

	const SourceEntry *entry = sourcemap_find(map, path);
	if (!entry)
		return EDIT_NOT_FOUND;

	const char *lit = new_literal;
	size_t lit_len = strlen(lit);
	while (lit_len && (lit[0] == ' ' || lit[0] == '\t')) {
		lit++;
		lit_len--;
	}
	while (lit_len && (lit[lit_len - 1] == ' ' || lit[lit_len - 1] == '\t' ||
	                   lit[lit_len - 1] == '\r' || lit[lit_len - 1] == '\n'))
		lit_len--;
	if (lit_len == 0) {
		if (err)
			*err = xstrdup("empty value");
		return EDIT_INVALID;
	}

	size_t old_len = entry->end - entry->start;
	size_t new_len = len - old_len + lit_len;
	char *buf = xmalloc(new_len + 1);
	memcpy(buf, text, entry->start);
	memcpy(buf + entry->start, lit, lit_len);
	memcpy(buf + entry->start + lit_len, text + entry->end, len - entry->end);
	buf[new_len] = '\0';

	char *parse_err = NULL;
	if (edit_validate(buf, new_len, &parse_err) != EDIT_OK) {
		free(buf);
		if (err)
			*err = parse_err;
		else
			free(parse_err);
		return EDIT_INVALID;
	}

	*out_text = buf;
	*out_len = new_len;
	return EDIT_OK;
}
