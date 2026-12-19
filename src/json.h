#ifndef PACKAGES_JSON_H
#define PACKAGES_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct JsonValue JsonValue;

struct JsonValue {
    JsonType type;
    union {
        bool bool_value;
        double number_value;
        char *string_value;
        struct {
            JsonValue **items;
            size_t count;
        } array;
        struct {
            char **keys;
            JsonValue **values;
            size_t count;
        } object;
    } as;
};

JsonValue *json_parse(const char *text, char *err, size_t err_size);
void json_free(JsonValue *v);
const JsonValue *json_object_get(const JsonValue *obj, const char *key);
const char *json_string(const JsonValue *v);
bool json_is_array(const JsonValue *v);
bool json_is_object(const JsonValue *v);

#endif
