#include "model.h"

#include "util.h"

#include <stdlib.h>
#include <string.h>

static const char *const type_names[] = {
	"boolean", "integer", "float", "string", "datetime", "array", "table", "array-of-tables",
};

const char *setting_type_name(SettingType type)
{
	return type_names[type];
}

SettingType model_value_type(const TomlValue *value)
{
	switch (value->type) {
	case TOML_BOOLEAN:
		return SETTING_BOOLEAN;
	case TOML_INTEGER:
		return SETTING_INTEGER;
	case TOML_FLOAT:
		return SETTING_FLOAT;
	case TOML_STRING:
		return SETTING_STRING;
	case TOML_DATETIME:
		return SETTING_DATETIME;
	case TOML_ARRAY:
		return SETTING_ARRAY;
	case TOML_TABLE:
	default:
		return SETTING_TABLE;
	}
}

/* Copies the current libtoml error (if any) and clears it. */
static char *take_toml_error(void)
{
	const TomlErr *err = toml_err();
	char *msg = NULL;
	if (err->code != TOML_OK)
		msg = xstrdup(err->message && err->message[0] ? err->message : "TOML parse error");
	toml_err_clear();
	return msg;
}

TomlTable *model_parse_text(const char *text, size_t len, char **err)
{
	if (err)
		*err = NULL;

	TomlTable *table = toml_load_nstr(text, len);
	char *msg = take_toml_error();
	if (!table) {
		free(msg);
		if (err)
			*err = xstrdup("TOML parse error");
		return NULL;
	}
	if (msg) {
		/* Defensive: a table and an error should not come together. */
		toml_table_free(table);
		if (err)
			*err = msg;
		else
			free(msg);
		return NULL;
	}
	return table;
}

static int is_array_of_tables(const TomlArray *array)
{
	if (array->len == 0)
		return 0;
	for (size_t i = 0; i < array->len; i++) {
		if (array->elements[i]->type != TOML_TABLE)
			return 0;
	}
	return 1;
}

static void push_setting(SettingList *out, const char *path, SettingType type)
{
	out->items = xrealloc(out->items, (out->count + 1) * sizeof *out->items);
	Setting *s = &out->items[out->count++];
	s->path = xstrdup(path);
	s->type = type;
}

static void flatten_table(const TomlTable *table, const char *prefix, SettingList *out)
{
	TomlTableIter it = toml_table_iter_new((TomlTable *)table);
	while (toml_table_iter_has_next(&it)) {
		TomlKeyValue *kv = toml_table_iter_get(&it);
		const TomlValue *v = kv->value;

		StrBuf path;
		strbuf_init(&path);
		if (prefix[0]) {
			strbuf_append(&path, prefix);
			strbuf_append_char(&path, '.');
		}
		strbuf_append_n(&path, kv->key->str, kv->key->len);

		if (v->type == TOML_TABLE) {
			if (v->value.table->len == 0)
				push_setting(out, path.data, SETTING_TABLE);
			else
				flatten_table(v->value.table, path.data, out);
		} else if (v->type == TOML_ARRAY && is_array_of_tables(v->value.array)) {
			const TomlArray *array = v->value.array;
			for (size_t i = 0; i < array->len; i++) {
				StrBuf elem;
				strbuf_init(&elem);
				strbuf_append(&elem, path.data);
				strbuf_appendf(&elem, "[%lu]", (unsigned long)i);
				flatten_table(array->elements[i]->value.table, elem.data, out);
				strbuf_free(&elem);
			}
		} else {
			push_setting(out, path.data, model_value_type(v));
		}

		strbuf_free(&path);
		toml_table_iter_next(&it);
	}
}

int model_flatten(const TomlTable *root, SettingList *out)
{
	out->items = NULL;
	out->count = 0;
	if (root)
		flatten_table(root, "", out);
	return 0;
}

const TomlValue *model_lookup(const TomlTable *root, const char *path)
{
	const TomlTable *table = root;
	const TomlValue *value = NULL;
	const char *p = path;

	while (*p) {
		/* component: name, optionally followed by [index] */
		const char *name = p;
		while (*p && *p != '.' && *p != '[')
			p++;
		size_t name_len = (size_t)(p - name);
		if (name_len == 0 || !table)
			return NULL;

		value = toml_table_getn(table, name, name_len);
		if (!value)
			return NULL;

		if (*p == '[') {
			if (value->type != TOML_ARRAY)
				return NULL;
			char *end;
			unsigned long index = strtoul(p + 1, &end, 10);
			if (*end != ']' || index >= value->value.array->len)
				return NULL;
			p = end + 1;
			value = value->value.array->elements[index];
		}

		if (*p == '.') {
			table = (value->type == TOML_TABLE) ? value->value.table : NULL;
			p++;
			continue;
		}
		return (*p == '\0') ? value : NULL;
	}
	return value;
}

void setting_list_free(SettingList *list)
{
	for (size_t i = 0; i < list->count; i++)
		free(list->items[i].path);
	free(list->items);
	list->items = NULL;
	list->count = 0;
}
