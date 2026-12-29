/* scan_toml_files: recursive, sorted, case-insensitive extension. */
#include "test_util.h"

#include "scan.h"

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: test_scan <fixture-config-dir>\n");
		return 2;
	}

	const char *expected[] = {
		"auction-house.toml",
		"better-sort.toml",
		"d2rloader.toml",
		"nested/extra.toml",
		"patterns.toml",
		"playerx.toml",
		"synthetic.toml",
	};
	size_t expected_count = sizeof expected / sizeof expected[0];

	StrList files;
	CHECK(scan_toml_files(argv[1], &files) == 0);
	CHECK(files.count == expected_count);
	for (size_t i = 0; i < files.count && i < expected_count; i++)
		CHECK_STR(files.items[i], expected[i]);
	strlist_free(&files);

	/* A missing root is reported, not treated as an empty folder. */
	CHECK(scan_toml_files("/definitely/not/a/directory", &files) == -1);
	strlist_free(&files);

	TEST_RESULT();
}
