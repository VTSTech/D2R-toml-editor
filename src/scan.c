#include "scan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

static char ascii_lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int ends_with_toml(const char *name)
{
	size_t n = strlen(name);
	if (n < 5 || name[n - 5] != '.')
		return 0;
	const char *ext = name + n - 4;
	return ascii_lower(ext[0]) == 't' && ascii_lower(ext[1]) == 'o' &&
	       ascii_lower(ext[2]) == 'm' && ascii_lower(ext[3]) == 'l';
}

/* Joins rel ("" or "dir/sub") and name with '/'. Caller frees. */
static char *join_rel(const char *rel, const char *name)
{
	char *joined = xmalloc(strlen(rel) + strlen(name) + 2);
	if (rel[0])
		sprintf(joined, "%s/%s", rel, name);
	else
		strcpy(joined, name);
	return joined;
}

#ifdef _WIN32

/* Windows file names are UTF-16; every name is converted to UTF-8 before
 * it is stored, and paths are converted back when a file is opened. */
static void scan_dir(const wchar_t *root_w, const char *rel, StrList *out)
{
	wchar_t *rel_w = utf8_to_wide(rel);
	if (!rel_w)
		return;

	/* pattern = root + "\" + rel (with '\' separators) + "*" */
	size_t rn = wcslen(root_w);
	size_t reln = wcslen(rel_w);
	wchar_t *pattern = xmalloc((rn + 1 + reln + 2) * sizeof(wchar_t));
	wcscpy(pattern, root_w);
	wcscat(pattern, L"\\");
	wcscat(pattern, rel_w);
	for (wchar_t *p = pattern + rn + 1; *p; p++) {
		if (*p == L'/')
			*p = L'\\';
	}
	wcscat(pattern, L"*");
	free(rel_w);

	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW(pattern, &fd);
	free(pattern);
	if (h == INVALID_HANDLE_VALUE)
		return;

	do {
		if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
			continue;
		char *name = wide_to_utf8(fd.cFileName);
		if (!name)
			continue;
		char *child = join_rel(rel, name);
		free(name);

		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			/* Reparse points (junctions, directory symlinks) are not
			 * followed: they can loop and are never config folders. */
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
				scan_dir(root_w, child, out);
			free(child);
		} else if (ends_with_toml(child)) {
			strlist_push(out, child);
		} else {
			free(child);
		}
	} while (FindNextFileW(h, &fd));

	FindClose(h);
}

int scan_toml_files(const char *root, StrList *out)
{
	strlist_init(out);

	wchar_t *root_w = utf8_to_wide(root);
	if (!root_w)
		return -1;
	DWORD attr = GetFileAttributesW(root_w);
	if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
		free(root_w);
		return -1;
	}
	scan_dir(root_w, "", out);
	free(root_w);

	strlist_sort(out);
	return 0;
}

#else

static void scan_dir(const char *root, const char *rel, StrList *out)
{
	char *full = join_rel(root, rel);
	DIR *dir = opendir(full);
	free(full);
	if (!dir)
		return;

	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		char *child = join_rel(rel, entry->d_name);
		char *full = join_rel(root, child);

		struct stat st;
		int is_dir = lstat(full, &st) == 0 && S_ISDIR(st.st_mode);
		free(full);

		if (is_dir) {
			scan_dir(root, child, out);
			free(child);
		} else if (ends_with_toml(child)) {
			strlist_push(out, child); /* the list owns it now */
		} else {
			free(child);
		}
	}
	closedir(dir);
}

int scan_toml_files(const char *root, StrList *out)
{
	strlist_init(out);

	struct stat st;
	if (stat(root, &st) != 0 || !S_ISDIR(st.st_mode))
		return -1;
	scan_dir(root, "", out);

	strlist_sort(out);
	return 0;
}

#endif
