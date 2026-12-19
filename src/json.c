#include "json.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    char *err;
    size_t err_size;
} Parser;

static void set_err(Parser *ps, const char *msg) {
    if (ps->err && ps->err_size > 0) {
        snprintf(ps->err, ps->err_size, "%s", msg);
        ps->err[0] = ps->err[0]; 
    }
}

static void skip_ws(Parser *ps) {
    while (*ps->p && isspace((unsigned char)*ps->p)) ps->p++;
}

static JsonValue *new_value(JsonType type) {
    JsonValue *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->type = type;
    return v;
}

void json_free(JsonValue *v) {
    if (!v) return;
    switch (v->type) {
    case JSON_STRING:
        free(v->as.string_value);
        break;
    case JSON_ARRAY:
        for (size_t i = 0; i < v->as.array.count; i++) json_free(v->as.array.items[i]);
        free(v->as.array.items);
        break;
    case JSON_OBJECT:
        for (size_t i = 0; i < v->as.object.count; i++) {
            free(v->as.object.keys[i]);
            json_free(v->as.object.values[i]);
        }
        free(v->as.object.keys);
        free(v->as.object.values);
        break;
    default:
        break;
    }
    free(v);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

static char *parse_string_raw(Parser *ps) {
    if (*ps->p != '"') { set_err(ps, "expected string"); return NULL; }
    ps->p++;
    size_t cap = 64;
    size_t len = 0;
    char *out = malloc(cap);
    if (!out) { set_err(ps, "out of memory"); return NULL; }

    while (*ps->p) {
        unsigned char c = (unsigned char)*ps->p++;
        if (c == '"') {
            out[len] = '\0';
            return out;
        }
        if (c == '\\') {
            unsigned char e = (unsigned char)*ps->p++;
            switch (e) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                int v = 0;
                for (int i = 0; i < 4; i++) {
                    int h = hex_val(*ps->p);
                    if (h < 0) { free(out); set_err(ps, "invalid unicode escape"); return NULL; }
                    ps->p++;
                    v = (v << 4) | h;
                }
                
                c = (v <= 0xFF) ? (unsigned char)v : '?';
                break;
            }
            default:
                free(out);
                set_err(ps, "invalid escape");
                return NULL;
            }
        } else if (c < 0x20) {
            free(out);
            set_err(ps, "control character in string");
            return NULL;
        }
        if (len + 2 > cap) {
            cap *= 2;
            char *tmp = realloc(out, cap);
            if (!tmp) { free(out); set_err(ps, "out of memory"); return NULL; }
            out = tmp;
        }
        out[len++] = (char)c;
    }

    free(out);
    set_err(ps, "unterminated string");
    return NULL;
}

static JsonValue *parse_value(Parser *ps);

static JsonValue *parse_array(Parser *ps) {
    if (*ps->p != '[') { set_err(ps, "expected array"); return NULL; }
    ps->p++;
    JsonValue *v = new_value(JSON_ARRAY);
    if (!v) { set_err(ps, "out of memory"); return NULL; }
    skip_ws(ps);
    if (*ps->p == ']') { ps->p++; return v; }

    for (;;) {
        skip_ws(ps);
        JsonValue *item = parse_value(ps);
        if (!item) { json_free(v); return NULL; }
        JsonValue **tmp = realloc(v->as.array.items, (v->as.array.count + 1) * sizeof(*tmp));
        if (!tmp) { json_free(item); json_free(v); set_err(ps, "out of memory"); return NULL; }
        v->as.array.items = tmp;
        v->as.array.items[v->as.array.count++] = item;
        skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == ']') { ps->p++; return v; }
        json_free(v);
        set_err(ps, "expected ',' or ']'");
        return NULL;
    }
}

static JsonValue *parse_object(Parser *ps) {
    if (*ps->p != '{') { set_err(ps, "expected object"); return NULL; }
    ps->p++;
    JsonValue *v = new_value(JSON_OBJECT);
    if (!v) { set_err(ps, "out of memory"); return NULL; }
    skip_ws(ps);
    if (*ps->p == '}') { ps->p++; return v; }

    for (;;) {
        skip_ws(ps);
        if (*ps->p != '"') { json_free(v); set_err(ps, "expected object key"); return NULL; }
        char *key = parse_string_raw(ps);
        if (!key) { json_free(v); return NULL; }
        skip_ws(ps);
        if (*ps->p != ':') { free(key); json_free(v); set_err(ps, "expected ':'"); return NULL; }
        ps->p++;
        skip_ws(ps);
        JsonValue *val = parse_value(ps);
        if (!val) { free(key); json_free(v); return NULL; }

        char **k2 = realloc(v->as.object.keys, (v->as.object.count + 1) * sizeof(*k2));
        JsonValue **v2 = realloc(v->as.object.values, (v->as.object.count + 1) * sizeof(*v2));
        if (!k2 || !v2) {
            free(key); json_free(val); json_free(v);
            
            set_err(ps, "out of memory");
            return NULL;
        }
        v->as.object.keys = k2;
        v->as.object.values = v2;
        v->as.object.keys[v->as.object.count] = key;
        v->as.object.values[v->as.object.count] = val;
        v->as.object.count++;

        skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == '}') { ps->p++; return v; }
        json_free(v);
        set_err(ps, "expected ',' or '}'");
        return NULL;
    }
}

static JsonValue *parse_number(Parser *ps) {
    const char *start = ps->p;
    char *end = NULL;
    errno = 0;
    double num = strtod(start, &end);
    if (end == start || errno == ERANGE || !isfinite(num)) {
        set_err(ps, "invalid number");
        return NULL;
    }
    ps->p = end;
    JsonValue *v = new_value(JSON_NUMBER);
    if (!v) { set_err(ps, "out of memory"); return NULL; }
    v->as.number_value = num;
    return v;
}

static JsonValue *parse_value(Parser *ps) {
    skip_ws(ps);
    if (*ps->p == '"') {
        JsonValue *v = new_value(JSON_STRING);
        if (!v) { set_err(ps, "out of memory"); return NULL; }
        v->as.string_value = parse_string_raw(ps);
        if (!v->as.string_value) { free(v); return NULL; }
        return v;
    }
    if (*ps->p == '{') return parse_object(ps);
    if (*ps->p == '[') return parse_array(ps);
    if (strncmp(ps->p, "true", 4) == 0) {
        JsonValue *v = new_value(JSON_BOOL); if (!v) { set_err(ps, "out of memory"); return NULL; }
        v->as.bool_value = true; ps->p += 4; return v;
    }
    if (strncmp(ps->p, "false", 5) == 0) {
        JsonValue *v = new_value(JSON_BOOL); if (!v) { set_err(ps, "out of memory"); return NULL; }
        v->as.bool_value = false; ps->p += 5; return v;
    }
    if (strncmp(ps->p, "null", 4) == 0) {
        JsonValue *v = new_value(JSON_NULL); if (!v) { set_err(ps, "out of memory"); return NULL; }
        ps->p += 4; return v;
    }
    if (*ps->p == '-' || isdigit((unsigned char)*ps->p)) return parse_number(ps);

    set_err(ps, "unexpected token");
    return NULL;
}

JsonValue *json_parse(const char *text, char *err, size_t err_size) {
    Parser ps = { .p = text, .err = err, .err_size = err_size };
    if (err && err_size) err[0] = '\0';
    JsonValue *v = parse_value(&ps);
    if (!v) return NULL;
    skip_ws(&ps);
    if (*ps.p != '\0') {
        set_err(&ps, "trailing data");
        json_free(v);
        return NULL;
    }
    return v;
}

const JsonValue *json_object_get(const JsonValue *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJECT) return NULL;
    for (size_t i = 0; i < obj->as.object.count; i++) {
        if (strcmp(obj->as.object.keys[i], key) == 0) return obj->as.object.values[i];
    }
    return NULL;
}

const char *json_string(const JsonValue *v) {
    if (!v || v->type != JSON_STRING) return NULL;
    return v->as.string_value;
}

bool json_is_array(const JsonValue *v) { return v && v->type == JSON_ARRAY; }
bool json_is_object(const JsonValue *v) { return v && v->type == JSON_OBJECT; }
