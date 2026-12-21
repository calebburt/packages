#include "common.h"
#include "state.h"
#include "config.h"
#include "json.h"

#include <stdio.h>
#include <string.h>

char *state_db_path(bool system, const char *root) {
    Paths p;
    config_get_paths(&p, root);
    const char *dir = system ? p.system_install_dir : p.user_install_dir;
    return pk_path_join2(dir, ".installed.json");
}

void state_free(InstalledList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

bool state_has(const InstalledList *list, const char *name) {
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].name, name) == 0) return true;
    }
    return false;
}

bool state_is_explicit(const InstalledList *list, const char *name) {
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].name, name) == 0) return list->items[i].explicit;
    }
    return false;
}

static int state_push(InstalledList *list, const char *name, bool explicit) {
    if (list->count == list->cap) {
        size_t newcap = list->cap ? list->cap * 2 : 32;
        InstalledEntry *tmp = realloc(list->items, newcap * sizeof(*tmp));
        if (!tmp) return -1;
        list->items = tmp;
        list->cap = newcap;
    }
    snprintf(list->items[list->count].name, sizeof(list->items[list->count].name), "%s", name);
    list->items[list->count].explicit = explicit;
    list->count++;
    return 0;
}

int state_load(bool system, const char *root, InstalledList *out) {
    out->items = NULL;
    out->count = 0;
    out->cap = 0;

    char *path = state_db_path(system, root);
    size_t len = 0;
    char *text = pk_read_file(path, &len);
    free(path);
    if (!text) return 0;

    char err[128];
    JsonValue *root_json = json_parse(text, err, sizeof(err));
    free(text);
    if (!root_json || !json_is_array(root_json)) {
        if (root_json) json_free(root_json);
        return 0;
    }

    for (size_t i = 0; i < root_json->as.array.count; i++) {
        const JsonValue *obj = root_json->as.array.items[i];
        if (!json_is_object(obj)) continue;
        const char *name = json_string(json_object_get(obj, "name"));
        if (!name) continue;
        const JsonValue *exp = json_object_get(obj, "explicit");
        bool explicit = exp && exp->type == JSON_BOOL ? exp->as.bool_value : false;
        (void)state_push(out, name, explicit);
    }

    json_free(root_json);
    return 0;
}

static char *json_escape_local(const char *s) {
    size_t n = strlen(s);
    size_t cap = n * 2 + 3;
    char *out = malloc(cap);
    if (!out) pk_die("out of memory");
    size_t j = 0;
    out[j++] = '"';
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            if (j + 3 > cap) { cap *= 2; char *t = realloc(out, cap); if (!t) pk_die("out of memory"); out = t; }
            out[j++] = '\\'; out[j++] = (char)c;
        } else if (c < 0x20) {
            if (j + 7 > cap) { cap *= 2; char *t = realloc(out, cap); if (!t) pk_die("out of memory"); out = t; }
            j += (size_t)snprintf(out + j, cap - j, "\\u%04x", c);
        } else {
            if (j + 2 > cap) { cap *= 2; char *t = realloc(out, cap); if (!t) pk_die("out of memory"); out = t; }
            out[j++] = (char)c;
        }
    }
    out[j++] = '"';
    out[j] = '\0';
    return out;
}

int state_save(bool system, const char *root, const InstalledList *list) {
    char *path = state_db_path(system, root);
    FILE *f = fopen(path, "wb");
    if (!f) {
        pk_warn("failed to write state: %s", path);
        free(path);
        return -1;
    }
    fputs("[\n", f);
    for (size_t i = 0; i < list->count; i++) {
        char *name = json_escape_local(list->items[i].name);
        fprintf(f, "  {\"name\": %s, \"explicit\": %s}%s\n",
            name, list->items[i].explicit ? "true" : "false",
            (i + 1 < list->count) ? "," : "");
        free(name);
    }
    fputs("]\n", f);
    int rc = fclose(f);
    free(path);
    return rc == 0 ? 0 : -1;
}

int state_mark_installed(bool system, const char *root, const char *name, bool explicit) {
    InstalledList list;
    if (state_load(system, root, &list) != 0) return -1;
    for (size_t i = 0; i < list.count; i++) {
        if (strcmp(list.items[i].name, name) == 0) {
            if (explicit) list.items[i].explicit = true;
            int rc = state_save(system, root, &list);
            state_free(&list);
            return rc;
        }
    }
    int rc = state_push(&list, name, explicit);
    if (rc == 0) rc = state_save(system, root, &list);
    state_free(&list);
    return rc;
}

int state_unmark(bool system, const char *root, const char *name) {
    InstalledList list;
    if (state_load(system, root, &list) != 0) return -1;
    size_t w = 0;
    for (size_t i = 0; i < list.count; i++) {
        if (strcmp(list.items[i].name, name) == 0) continue;
        if (w != i) list.items[w] = list.items[i];
        w++;
    }
    list.count = w;
    int rc = state_save(system, root, &list);
    state_free(&list);
    return rc;
}
