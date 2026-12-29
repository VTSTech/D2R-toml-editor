/* Discovery of the toml files under a config root. */
#ifndef TOML_EDITOR_SCAN_H
#define TOML_EDITOR_SCAN_H

#include "util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Recursively collects every *.toml file under root (extension matched
 * case-insensitively, symbolic links and junctions are not followed).
 * Paths are stored relative to root with '/' separators, sorted with
 * strcmp. Returns 0 on success (the list may be empty), -1 when root is
 * not a directory or cannot be opened. */
int scan_toml_files(const char *root, StrList *out);

#ifdef __cplusplus
}
#endif

#endif
