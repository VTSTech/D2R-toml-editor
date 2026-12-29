/* Locates every key = value assignment in a TOML document so an edit can
 * replace exactly the value bytes and leave the rest of the file alone. */
#ifndef TOML_EDITOR_SOURCEMAP_H
#define TOML_EDITOR_SOURCEMAP_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One key = value assignment located in a TOML document. Paths use the
 * dotted table path plus the key; an array-of-tables element is written
 * as name[index], e.g. "player-count.hotkeys[0].keys". */
typedef struct SourceEntry {
	char *path;      /* dotted key path */
	char *raw_value; /* value text exactly as written (no trailing comment) */
	char *comment;   /* see sourcemap_build; NULL when there is none */
	size_t start;    /* byte offset of the first value character */
	size_t end;      /* one past the last value character */
	int line;        /* 1-based line number of the assignment */
} SourceEntry;

typedef struct SourceMap {
	SourceEntry *entries;
	size_t count;
} SourceMap;

/* Scans text (UTF-8, a BOM is skipped) and records every assignment in
 * document order. Lines it cannot make sense of are skipped: libtoml is
 * the authority on whether the file is valid TOML. Returns 0.
 *
 * entry->comment is the comment that documents the value, as written but
 * without the leading "#" of each line and with "\r\n" between lines: the
 * block of comment lines above the key (blank lines inside the block are
 * kept as empty lines) followed by a comment on the key's own line. A key
 * without a comment of its own gets the comment of its table header
 * ([table] or [[array]] and the block above it), so a section description
 * still shows for its keys. NULL when there is nothing to show. */
int sourcemap_build(const char *text, size_t len, SourceMap *map);

/* Returns the first entry for path, or NULL. */
const SourceEntry *sourcemap_find(const SourceMap *map, const char *path);

void sourcemap_free(SourceMap *map);

#ifdef __cplusplus
}
#endif

#endif
