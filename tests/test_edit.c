/* edit_apply splices only the value bytes, rejects what breaks the TOML,
 * and the atomic write round-trips. */
#include "test_util.h"

#include "edit.h"
#include "model.h"
#include "sourcemap.h"

static TomlTable *parse(const char *text, size_t len)
{
	char *err = NULL;
	TomlTable *root = model_parse_text(text, len, &err);
	if (!root) {
		fprintf(stderr, "edited text does not parse: %s\n", err ? err : "?");
		test_failures++;
		free(err);
	}
	return root;
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: test_edit <fixture-config-dir> <scratch-file>\n");
		return 2;
	}
	const char *dir = argv[1];
	const char *scratch = argv[2];

	/* ---------------------------------------------------- scalar edits */
	size_t len;
	char *text = read_fixture(dir, "auction-house.toml", &len);
	SourceMap map;
	sourcemap_build(text, len, &map);

	const SourceEntry *enabled = sourcemap_find(&map, "auction-house.enabled");
	CHECK(enabled != NULL);
	if (enabled)
		CHECK_STR(enabled->raw_value, "true");

	char *out = NULL, *err = NULL;
	size_t out_len = 0;

	/* true -> false: one byte longer, everything else byte-identical */
	CHECK(edit_apply(text, len, &map, "auction-house.enabled", "false", &out, &out_len,
	                 &err) == EDIT_OK);
	CHECK(out != NULL && out_len == len + 1);
	if (out && enabled) {
		CHECK(strncmp(out, text, enabled->start) == 0);
		CHECK(strcmp(out + enabled->start + 5, text + enabled->end) == 0);
		CHECK(out[enabled->start] == 'f');
	}
	CHECK(strstr(out, "# The plugin does its own HTTP (WinHTTP)") != NULL);
	TomlTable *root = parse(out, out_len);
	const TomlValue *v = root ? model_lookup(root, "auction-house.enabled") : NULL;
	CHECK(v != NULL && v->type == TOML_BOOLEAN && v->value.boolean == TOML_FALSE);
	toml_table_free(root);

	/* a different string value (3 bytes shorter); the comment on the next
	 * line survives; the whitespace around the literal is trimmed */
	char *out2 = NULL;
	size_t out2_len = 0;
	CHECK(edit_apply(text, len, &map, "auction-house.server_url",
	                 "  \"https://example.invalid:8787\"  \n", &out2, &out2_len,
	                 &err) == EDIT_OK);
	CHECK(out2 != NULL && out2_len == len - 3);
	CHECK(out2 && strstr(out2, "# From the register form on the website") != NULL);
	root = out2 ? parse(out2, out2_len) : NULL;
	v = root ? model_lookup(root, "auction-house.server_url") : NULL;
	CHECK(v != NULL && v->type == TOML_STRING && v->value.string->len == 28);
	CHECK(v && strncmp(v->value.string->str, "https://example.invalid:8787",
	                   v->value.string->len) == 0);
	toml_table_free(root);

	/* an integer */
	char *out3 = NULL;
	size_t out3_len = 0;
	CHECK(edit_apply(text, len, &map, "auction-house.poll_seconds", "30", &out3,
	                 &out3_len, &err) == EDIT_OK);
	root = out3 ? parse(out3, out3_len) : NULL;
	v = root ? model_lookup(root, "auction-house.poll_seconds") : NULL;
	CHECK(v != NULL && v->type == TOML_INTEGER && v->value.integer == 30);
	toml_table_free(root);

	/* ---------------------------------------------------- rejected edits */
	char *bad = (char *)"unchanged";
	size_t bad_len = 123;
	CHECK(edit_apply(text, len, &map, "auction-house.enabled", "tru", &bad, &bad_len,
	                 &err) == EDIT_INVALID);
	CHECK(err != NULL && err[0] != '\0');
	free(err);
	err = NULL;

	CHECK(edit_apply(text, len, &map, "auction-house.enabled", "   ", &bad, &bad_len,
	                 &err) == EDIT_INVALID);
	free(err);
	err = NULL;

	CHECK(edit_apply(text, len, &map, "auction-house.no_such_key", "1", &bad, &bad_len,
	                 &err) == EDIT_NOT_FOUND);

	sourcemap_free(&map);
	free(out);
	free(out2);
	free(out3);
	free(text);

	/* ----------------------------------------- arrays and array-of-tables */
	text = read_fixture(dir, "synthetic.toml", &len);
	sourcemap_build(text, len, &map);

	const SourceEntry *values = sourcemap_find(&map, "list.values");
	CHECK(values != NULL && values->end - values->start > 20);

	out = NULL;
	CHECK(edit_apply(text, len, &map, "list.values", "[\"x\", \"y\"]", &out, &out_len,
	                 &err) == EDIT_OK);
	CHECK(out != NULL && out_len < len);
	CHECK(out && strstr(out, "nested = [[1, 2], [3]]") != NULL); /* the next key */
	CHECK(out && strstr(out, "# Synthetic fixture") != NULL);    /* the comments */
	root = out ? parse(out, out_len) : NULL;
	v = root ? model_lookup(root, "list.values") : NULL;
	CHECK(v != NULL && v->type == TOML_ARRAY && v->value.array->len == 2);
	toml_table_free(root);
	free(out);

	/* an element of an array-of-tables: the other element is untouched */
	out = NULL;
	CHECK(edit_apply(text, len, &map, "hotkeys[1].players", "8", &out, &out_len,
	                 &err) == EDIT_OK);
	root = out ? parse(out, out_len) : NULL;
	v = root ? model_lookup(root, "hotkeys[1].players") : NULL;
	CHECK(v != NULL && v->type == TOML_INTEGER && v->value.integer == 8);
	v = root ? model_lookup(root, "hotkeys[0].players") : NULL;
	CHECK(v != NULL && v->value.integer == 1);
	CHECK(out && strstr(out, "keys = \"Shift+2\"") != NULL);
	toml_table_free(root);

	/* ------------------------------------------------ atomic write round trip */
	char *back = NULL;
	size_t back_len = 0;
	CHECK(out != NULL);
	if (out) {
		CHECK(util_write_file_atomic(scratch, out, out_len) == 0);
		CHECK(util_read_file(scratch, &back, &back_len) == 0);
		CHECK(back != NULL && back_len == out_len);
		CHECK(back && memcmp(back, out, out_len) == 0);
		free(back);
		back = NULL;
		remove(scratch);
	}

	/* writing twice replaces the file (the rename-over-existing path) */
	CHECK(util_write_file_atomic(scratch, "a = 1\n", 6) == 0);
	CHECK(util_write_file_atomic(scratch, "a = 2\n", 6) == 0);
	CHECK(util_read_file(scratch, &back, &back_len) == 0);
	CHECK(back && back_len == 6 && memcmp(back, "a = 2\n", 6) == 0);
	free(back);
	remove(scratch);

	free(out);
	sourcemap_free(&map);
	free(text);

	/* ------------------------------------------- string value helpers */
	char *decoded = edit_decode_basic_string("\"http://d2r-ah.vts-tech.org:8787\"");
	CHECK_STR(decoded, "http://d2r-ah.vts-tech.org:8787");
	free(decoded);

	/* every escape kind, unicode included */
	decoded = edit_decode_basic_string("\"a\\\"b\\\\c\\n\\u00e9 \\U0001F600\\t\"");
	CHECK_STR(decoded, "a\"b\\c\n\xC3\xA9 \xF0\x9F\x98\x80\t");
	free(decoded);

	CHECK(edit_decode_basic_string("'literal'") == NULL);
	CHECK(edit_decode_basic_string("\"\"\"multi\"\"\"") == NULL);
	CHECK(edit_decode_basic_string("\"bad \\q\"") == NULL);
	CHECK(edit_decode_basic_string("\"unterminated") == NULL);
	CHECK(edit_decode_basic_string("42") == NULL);

	char *encoded = edit_encode_basic_string("He said \"hi\"\\back\n");
	CHECK_STR(encoded, "\"He said \\\"hi\\\"\\\\back\\n\"");
	free(encoded);

	/* encode + decode round trip on awkward content */
	const char *samples[] = {
		"plain",
		"",
		"\"quoted\" with \\ and \t tab",
		"\xC3\xA9\xE2\x82\xAC \xF0\x9F\x98\x80",
		"\x01\x7F",
	};
	for (size_t i = 0; i < sizeof samples / sizeof samples[0]; i++) {
		char *enc = edit_encode_basic_string(samples[i]);
		char *dec = edit_decode_basic_string(enc);
		CHECK_STR(dec, samples[i]);
		free(dec);
		free(enc);
	}

	/* an encoded string spliced into a document parses back to the text */
	text = read_fixture(dir, "auction-house.toml", &len);
	sourcemap_build(text, len, &map);
	char *message = edit_encode_basic_string("Say \"hi\"\t\\ done");
	CHECK(edit_apply(text, len, &map, "auction-house.token", message, &out, &out_len,
	                 &err) == EDIT_OK);
	root = out ? parse(out, out_len) : NULL;
	v = root ? model_lookup(root, "auction-house.token") : NULL;
	CHECK(v != NULL && v->type == TOML_STRING && v->value.string->len == 15);
	CHECK(v && memcmp(v->value.string->str, "Say \"hi\"\t\\ done", v->value.string->len) == 0);
	toml_table_free(root);
	free(out);
	free(message);
	sourcemap_free(&map);
	free(text);

	TEST_RESULT();
}
