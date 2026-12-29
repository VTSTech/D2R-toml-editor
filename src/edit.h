/* Applying an edit: splice the new value into the document, then let
 * libtoml decide whether the result is still valid TOML. */
#ifndef TOML_EDITOR_EDIT_H
#define TOML_EDITOR_EDIT_H

#include <stddef.h>

#include "sourcemap.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
	EDIT_OK = 0,
	EDIT_NOT_FOUND = -1, /* no assignment with that path */
	EDIT_INVALID = -2,   /* result is not valid TOML; *err has the message */
	EDIT_IO = -3         /* reading or writing the file failed */
};

/* Replaces the value of the assignment at path with new_literal (leading
 * and trailing whitespace is trimmed), re-parses the result and hands back
 * the new document text (malloc'd, caller frees). Every other byte of the
 * document stays as it was. */
int edit_apply(const char *text, size_t len, const SourceMap *map, const char *path,
               const char *new_literal, char **out_text, size_t *out_len, char **err);

/* Returns 0 when text is valid TOML, EDIT_INVALID otherwise (*err receives
 * the parser message when err is non-NULL; caller frees). */
int edit_validate(const char *text, size_t len, char **err);

/* Helpers for editing a string value as plain text. */
/* If raw is a single-line basic string ("..."), returns a malloc'd copy of
 * its decoded content (escape sequences resolved, UTF-8 passed through).
 * Returns NULL for anything else (literal, multi-line or not a string). */
char *edit_decode_basic_string(const char *raw);

/* Returns raw as a malloc'd basic-string literal: quotes added, quotes,
 * backslashes and control characters escaped, UTF-8 passed through. */
char *edit_encode_basic_string(const char *content);

#ifdef __cplusplus
}
#endif

#endif
