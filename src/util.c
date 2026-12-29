#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

/* ---------------------------------------------------------------- allocation */

static void die_oom(void)
{
	fprintf(stderr, "toml-editor: out of memory\n");
	abort();
}

void *xmalloc(size_t size)
{
	void *p = malloc(size ? size : 1);
	if (!p)
		die_oom();
	return p;
}

void *xrealloc(void *ptr, size_t size)
{
	void *p = realloc(ptr, size ? size : 1);
	if (!p)
		die_oom();
	return p;
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *p = xmalloc(n);
	memcpy(p, s, n);
	return p;
}

char *xstrndup(const char *s, size_t n)
{
	char *p = xmalloc(n + 1);
	memcpy(p, s, n);
	p[n] = '\0';
	return p;
}

/* --------------------------------------------------------------- string buffer */

void strbuf_init(StrBuf *sb)
{
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
}

static void strbuf_reserve(StrBuf *sb, size_t extra)
{
	if (sb->len + extra + 1 > sb->cap) {
		size_t cap = sb->cap ? sb->cap : 64;
		while (sb->len + extra + 1 > cap)
			cap *= 2;
		sb->data = xrealloc(sb->data, cap);
		sb->cap = cap;
	}
}

void strbuf_append_n(StrBuf *sb, const char *s, size_t n)
{
	strbuf_reserve(sb, n);
	memcpy(sb->data + sb->len, s, n);
	sb->len += n;
	sb->data[sb->len] = '\0';
}

void strbuf_append(StrBuf *sb, const char *s)
{
	strbuf_append_n(sb, s, strlen(s));
}

void strbuf_append_char(StrBuf *sb, char c)
{
	strbuf_append_n(sb, &c, 1);
}

void strbuf_appendf(StrBuf *sb, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;

	strbuf_reserve(sb, (size_t)n);
	va_start(ap, fmt);
	vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap);
	va_end(ap);
	sb->len += (size_t)n;
}

void strbuf_free(StrBuf *sb)
{
	free(sb->data);
	strbuf_init(sb);
}

/* --------------------------------------------------------------- string list */

void strlist_init(StrList *list)
{
	list->items = NULL;
	list->count = 0;
	list->cap = 0;
}

void strlist_push(StrList *list, char *owned)
{
	if (list->count == list->cap) {
		list->cap = list->cap ? list->cap * 2 : 16;
		list->items = xrealloc(list->items, list->cap * sizeof *list->items);
	}
	list->items[list->count++] = owned;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

void strlist_sort(StrList *list)
{
	if (list->count > 1)
		qsort(list->items, list->count, sizeof *list->items, cmp_str);
}

void strlist_free(StrList *list)
{
	for (size_t i = 0; i < list->count; i++)
		free(list->items[i]);
	free(list->items);
	strlist_init(list);
}

/* ----------------------------------------------------------------- file IO */

static FILE *open_read(const char *path)
{
#ifdef _WIN32
	wchar_t *wpath = utf8_to_wide(path);
	if (!wpath)
		return NULL;
	FILE *f = _wfopen(wpath, L"rb");
	free(wpath);
	return f;
#else
	return fopen(path, "rb");
#endif
}

static FILE *open_write(const char *path)
{
#ifdef _WIN32
	wchar_t *wpath = utf8_to_wide(path);
	if (!wpath)
		return NULL;
	FILE *f = _wfopen(wpath, L"wb");
	free(wpath);
	return f;
#else
	return fopen(path, "wb");
#endif
}

static void remove_file(const char *path)
{
#ifdef _WIN32
	wchar_t *wpath = utf8_to_wide(path);
	if (wpath) {
		_wremove(wpath);
		free(wpath);
	}
#else
	remove(path);
#endif
}

int util_read_file(const char *path, char **data, size_t *len)
{
	*data = NULL;
	*len = 0;

	FILE *f = open_read(path);
	if (!f)
		return -1;

	size_t cap = 4096, used = 0;
	char *buf = xmalloc(cap);
	for (;;) {
		if (used == cap) {
			cap *= 2;
			buf = xrealloc(buf, cap);
		}
		size_t n = fread(buf + used, 1, cap - used, f);
		used += n;
		if (n == 0)
			break;
	}
	int failed = ferror(f);
	fclose(f);
	if (failed) {
		free(buf);
		return -1;
	}

	buf = xrealloc(buf, used + 1);
	buf[used] = '\0';
	*data = buf;
	*len = used;
	return 0;
}

int util_write_file_atomic(const char *path, const char *data, size_t len)
{
	char *tmp = xmalloc(strlen(path) + 5);
	strcpy(tmp, path);
	strcat(tmp, ".tmp");

	FILE *f = open_write(tmp);
	if (!f) {
		free(tmp);
		return -1;
	}
	int ok = fwrite(data, 1, len, f) == len;
	if (fclose(f) != 0)
		ok = 0;
	if (!ok) {
		remove_file(tmp);
		free(tmp);
		return -1;
	}

#ifdef _WIN32
	/* The MSVCRT rename() refuses to replace an existing file. */
	wchar_t *wtmp = utf8_to_wide(tmp);
	wchar_t *wpath = utf8_to_wide(path);
	int replaced = wtmp && wpath &&
		MoveFileExW(wtmp, wpath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
	free(wtmp);
	free(wpath);
	if (!replaced) {
		remove_file(tmp);
		free(tmp);
		return -1;
	}
#else
	if (rename(tmp, path) != 0) {
		remove_file(tmp);
		free(tmp);
		return -1;
	}
#endif
	free(tmp);
	return 0;
}

/* ------------------------------------------------------- UTF-8 <-> UTF-16 */

#ifdef _WIN32
wchar_t *utf8_to_wide(const char *utf8)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
	if (n <= 0)
		return NULL;
	wchar_t *w = xmalloc((size_t)n * sizeof(wchar_t));
	if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n) != n) {
		free(w);
		return NULL;
	}
	return w;
}

char *wide_to_utf8(const wchar_t *wide)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
	if (n <= 0)
		return NULL;
	char *s = xmalloc((size_t)n);
	if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, s, n, NULL, NULL) != n) {
		free(s);
		return NULL;
	}
	return s;
}
#endif
