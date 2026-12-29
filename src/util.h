/* Shared helpers for the toml-editor core: allocation, a growable string
 * buffer, string lists, file IO and (Windows) UTF-8 <-> UTF-16 conversion.
 * All text handled by the core is UTF-8. */
#ifndef TOML_EDITOR_UTIL_H
#define TOML_EDITOR_UTIL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Allocation helpers that abort the process on out-of-memory (a desktop
 * tool has nothing better to do). */
void *xmalloc(size_t size);
void *xrealloc(void *ptr, size_t size);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);

/* Growable, always NUL-terminated string buffer. */
typedef struct StrBuf {
	char *data;
	size_t len;
	size_t cap;
} StrBuf;

void strbuf_init(StrBuf *sb);
void strbuf_append_n(StrBuf *sb, const char *s, size_t n);
void strbuf_append(StrBuf *sb, const char *s);
void strbuf_append_char(StrBuf *sb, char c);
void strbuf_appendf(StrBuf *sb, const char *fmt, ...);
/* Frees the buffer and resets *sb to the empty state. */
void strbuf_free(StrBuf *sb);

/* Growable list of owned strings. */
typedef struct StrList {
	char **items;
	size_t count;
	size_t cap;
} StrList;

/* Stores list in the empty state. */
void strlist_init(StrList *list);
/* Appends a string the list now owns. */
void strlist_push(StrList *list, char *owned);
/* Sorts the items with strcmp. */
void strlist_sort(StrList *list);
void strlist_free(StrList *list);

/* Reads a whole file into a NUL-terminated buffer. The terminator is not
 * counted in *len. Returns 0 on success (caller frees *data), -1 on error. */
int util_read_file(const char *path, char **data, size_t *len);

/* Writes len bytes to path through "<path>.tmp" in the same directory
 * followed by a replace, so a failed write never leaves a half-written
 * config behind. Returns 0 on success, -1 on error. */
int util_write_file_atomic(const char *path, const char *data, size_t len);

#ifdef _WIN32
/* UTF-8 <-> UTF-16 conversion (paths and text for the Win32 W APIs).
 * Both return a malloc'd string (caller frees) or NULL on failure. */
wchar_t *utf8_to_wide(const char *utf8);
char *wide_to_utf8(const wchar_t *wide);
#endif

#ifdef __cplusplus
}
#endif

#endif
