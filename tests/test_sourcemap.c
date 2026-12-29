/* The source map must agree with libtoml on every assignment of every
 * fixture (both directions), and the spans must point at the value text. */
#include "test_util.h"

#include "model.h"
#include "sourcemap.h"

static void check_fixture(const char *dir, const char *name)
{
	size_t len;
	char *text = read_fixture(dir, name, &len);

	SourceMap map;
	CHECK(sourcemap_build(text, len, &map) == 0);

	char *err = NULL;
	TomlTable *root = model_parse_text(text, len, &err);
	if (!root) {
		fprintf(stderr, "%s: libtoml rejected the fixture: %s\n", name, err ? err : "?");
		test_failures++;
		free(err);
		sourcemap_free(&map);
		free(text);
		return;
	}

	SettingList list;
	model_flatten(root, &list);

	/* libtoml -> source map (tables are not assignments, they are skipped) */
	size_t assignments = 0;
	for (size_t i = 0; i < list.count; i++) {
		const Setting *s = &list.items[i];
		if (s->type == SETTING_TABLE)
			continue;
		assignments++;

		const SourceEntry *e = sourcemap_find(&map, s->path);
		if (!e) {
			fprintf(stderr, "%s: no source entry for \"%s\"\n", name, s->path);
			test_failures++;
			continue;
		}
		CHECK(e->start <= e->end && e->end <= len);
		CHECK(e->end - e->start == strlen(e->raw_value));
		CHECK(memcmp(text + e->start, e->raw_value, e->end - e->start) == 0);
		CHECK(e->raw_value[0] != '#');
		CHECK(e->line >= 1);
	}

	/* source map -> libtoml */
	for (size_t i = 0; i < map.count; i++) {
		if (!model_lookup(root, map.entries[i].path)) {
			fprintf(stderr, "%s: source entry \"%s\" is not in the libtoml model\n",
			        name, map.entries[i].path);
			test_failures++;
		}
	}

	printf("%-18s %4zu assignments / %4zu source entries\n", name, assignments, map.count);
	CHECK(assignments == map.count);

	setting_list_free(&list);
	toml_table_free(root);
	sourcemap_free(&map);
	free(text);
}

static void check_synthetic(const char *dir)
{
	size_t len;
	char *text = read_fixture(dir, "synthetic.toml", &len);

	SourceMap map;
	sourcemap_build(text, len, &map);

	const SourceEntry *e;

	/* a trailing comment stays outside the value */
	e = sourcemap_find(&map, "title");
	CHECK(e != NULL);
	if (e) {
		CHECK_STR(e->raw_value, "\"synthetic\"");
		CHECK(e->line == 4);
	}

	/* array-of-tables elements are indexed, nested tables land in the
	 * element that is open at that point */
	e = sourcemap_find(&map, "hotkeys[0].keys");
	CHECK(e != NULL);
	if (e)
		CHECK_STR(e->raw_value, "\"Shift+1\"");
	e = sourcemap_find(&map, "hotkeys[1].keys");
	CHECK(e != NULL);
	if (e)
		CHECK_STR(e->raw_value, "\"Shift+2\"");
	e = sourcemap_find(&map, "hotkeys[0].meta.note");
	CHECK(e != NULL);
	if (e)
		CHECK_STR(e->raw_value, "\"first\"");
	e = sourcemap_find(&map, "hotkeys[1].meta.note");
	CHECK(e != NULL);
	if (e)
		CHECK_STR(e->raw_value, "\"second\"");

	/* a multi-line array is one span covering everything between the
	 * brackets (inner comments included: replacing the array replaces
	 * all of it) */
	e = sourcemap_find(&map, "list.values");
	CHECK(e != NULL);
	if (e) {
		CHECK(memchr(e->raw_value, '\n', strlen(e->raw_value)) != NULL);
		CHECK(strstr(e->raw_value, "\"one\",   # first") != NULL);
		CHECK(strstr(e->raw_value, "\"three\"") != NULL);
		CHECK(e->line == 28);
	}

	e = sourcemap_find(&map, "list.nested");
	CHECK(e != NULL);
	if (e)
		CHECK_STR(e->raw_value, "[[1, 2], [3]]");

	/* comments: the key's own block plus a trailing comment, otherwise
	 * the comment of its table header */
	e = sourcemap_find(&map, "title");
	CHECK(e && e->comment && strstr(e->comment, "Synthetic fixture") != NULL);
	CHECK(e && e->comment && strstr(e->comment, "trailing comment") != NULL);
	e = sourcemap_find(&map, "count");
	CHECK(e && e->comment == NULL);
	e = sourcemap_find(&map, "owner.name");
	CHECK_STR(e ? e->comment : NULL,
	          "Who owns the list.\r\nSecond line of the block.\r\ndisplay name");
	e = sourcemap_find(&map, "hotkeys[0].keys");
	CHECK_STR(e ? e->comment : NULL, "First hotkey.");
	e = sourcemap_find(&map, "hotkeys[1].keys"); /* second element: no header comment */
	CHECK(e && e->comment == NULL);
	e = sourcemap_find(&map, "list.values");
	CHECK(e && e->comment == NULL);

	CHECK(sourcemap_find(&map, "nope") == NULL);

	sourcemap_free(&map);
	free(text);
}

/* Comment extraction on real config files. */
static void check_comments(const char *dir)
{
	size_t len;
	char *text = read_fixture(dir, "auction-house.toml", &len);
	SourceMap map;
	sourcemap_build(text, len, &map);

	const SourceEntry *e = sourcemap_find(&map, "auction-house.server_url");
	CHECK_STR(e ? e->comment : NULL, "The Pi on the LAN:");
	/* no comment of its own: the [auction-house] header's block */
	e = sourcemap_find(&map, "auction-house.enabled");
	CHECK(e && e->comment && strstr(e->comment, "WinHTTP") != NULL);
	sourcemap_free(&map);
	free(text);

	text = read_fixture(dir, "d2rloader.toml", &len);
	sourcemap_build(text, len, &map);
	e = sourcemap_find(&map, "d2rloader.backups.enabled");
	CHECK(e && e->comment && strstr(e->comment, "Back up an offline character") != NULL);
	e = sourcemap_find(&map, "d2rloader.default_mod");
	CHECK(e && e->comment && strstr(e->comment, "Launch this mod automatically.") != NULL);
	e = sourcemap_find(&map, "d2rloader.skip_title_screen");
	CHECK_STR(e ? e->comment : NULL, "Skip the title screen.");
	sourcemap_free(&map);
	free(text);
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: test_sourcemap <fixture-config-dir>\n");
		return 2;
	}

	const char *fixtures[] = {
		"auction-house.toml", "better-sort.toml", "d2rloader.toml",
		"nested/extra.toml",   "patterns.toml",    "playerx.toml",
		"synthetic.toml",
	};
	for (size_t i = 0; i < sizeof fixtures / sizeof fixtures[0]; i++)
		check_fixture(argv[1], fixtures[i]);

	check_synthetic(argv[1]);
	check_comments(argv[1]);

	TEST_RESULT();
}
