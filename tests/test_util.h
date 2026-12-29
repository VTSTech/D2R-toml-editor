/* Minimal check helpers shared by the test programs (no framework). */
#ifndef TOML_EDITOR_TEST_UTIL_H
#define TOML_EDITOR_TEST_UTIL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

static int test_failures = 0;

#define CHECK(cond)                                                          \
	do {                                                                     \
		if (!(cond)) {                                                       \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,       \
			        __LINE__, #cond);                                       \
			test_failures++;                                                 \
		}                                                                    \
	} while (0)

#define CHECK_STR(actual, expected)                                          \
	do {                                                                     \
		const char *a_ = (actual), *e_ = (expected);                         \
		if (!a_ || !e_ || strcmp(a_, e_) != 0) {                             \
			fprintf(stderr, "%s:%d: CHECK_STR failed: \"%s\" != \"%s\"\n", \
			        __FILE__, __LINE__, a_ ? a_ : "(null)",                 \
			        e_ ? e_ : "(null)");                                    \
			test_failures++;                                                 \
		}                                                                    \
	} while (0)

/* Reads fixtures/<name>; exits with status 2 when it cannot be read. */
static inline char *read_fixture(const char *dir, const char *name, size_t *len)
{
	char path[2048];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	char *data = NULL;
	if (util_read_file(path, &data, len) != 0) {
		fprintf(stderr, "cannot read fixture %s\n", path);
		exit(2);
	}
	return data;
}

#define TEST_RESULT() return test_failures ? 1 : 0

#endif
