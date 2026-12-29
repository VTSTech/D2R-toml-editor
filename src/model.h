/* The parsed document: libtoml is the authority on validity and types. */
#ifndef TOML_EDITOR_MODEL_H
#define TOML_EDITOR_MODEL_H

#include "toml.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	SETTING_BOOLEAN,
	SETTING_INTEGER,
	SETTING_FLOAT,
	SETTING_STRING,
	SETTING_DATETIME,
	SETTING_ARRAY,
	SETTING_TABLE,
	SETTING_AOT
} SettingType;

const char *setting_type_name(SettingType type);

typedef struct Setting {
	char *path;
	SettingType type;
} Setting;

typedef struct SettingList {
	Setting *items;
	size_t count;
} SettingList;

/* Parses TOML text with libtoml. Returns the table (free with
 * toml_table_free) or NULL; on failure *err (if non-NULL) receives a
 * malloc'd copy of the parser message. */
TomlTable *model_parse_text(const char *text, size_t len, char **err);

/* Flattens a parsed table into settings in document order, using the same
 * dotted paths as the source map (array-of-tables elements as name[i]). */
int model_flatten(const TomlTable *root, SettingList *out);

/* Returns the value at a dotted path (same naming as the source map), or
 * NULL when the path does not exist. */
const TomlValue *model_lookup(const TomlTable *root, const char *path);

SettingType model_value_type(const TomlValue *value);

void setting_list_free(SettingList *list);

#ifdef __cplusplus
}
#endif

#endif
