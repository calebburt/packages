#include "repo.h"

#include "fetch.h"
#include "json.h"

#include <stdio.h>
#include <string.h>

char *repo_join_url(const char *base, const char *path) {
    if (strncmp(path, "http://", 7) == 0 || strncmp(path, "https://", 8) == 0) {
        return pk_xstrdup(path);
    }

    size_t nb = strlen(base);
    size_t np = strlen(path);
    bool base_slash = nb > 0 && base[nb - 1] == '/';
    bool path_slash = np > 0 && path[0] == '/';
    char *out = NULL;

    if (base_slash && path_slash) {
        out = malloc(nb + np);
        if (!out) pk_die("out of memory");
        memcpy(out, base, nb);
        memcpy(out + nb, path + 1, np);
    } else if (!base_slash && !path_slash) {
        out = malloc(nb + 1 + np + 1);
        if (!out) pk_die("out of memory");
        memcpy(out, base, nb);
        out[nb] = '/';
        memcpy(out + nb + 1, path, np + 1);
    } else {
        out = malloc(nb + np + 1);
        if (!out) pk_die("out of memory");
        memcpy(out, base, nb);
        memcpy(out + nb, path, np + 1);
    }
    return out;
}

static int parse_package(const JsonValue *obj, const char *server, Package *out) {
    if (!json_is_object(obj)) return -1;
    memset(out, 0, sizeof(*out));

    const char *name = json_string(json_object_get(obj, "name"));
    const char *path = json_string(json_object_get(obj, "path"));
    const char *desc = json_string(json_object_get(obj, "description"));
    const JsonValue *deps = json_object_get(obj, "deps");

    if (!name || !path) return -1;
    snprintf(out->name, sizeof(out->name), "%s", name);

    char *url = repo_join_url(server, path);
    snprintf(out->url, sizeof(out->url), "%s", url);
    free(url);

    snprintf(out->description, sizeof(out->description), "%s", desc ? desc : "");

    out->dep_count = 0;
    if (deps && json_is_array(deps)) {
        for (size_t i = 0; i < deps->as.array.count && i < PKG_MAX_DEPS; i++) {
            const char *d = json_string(deps->as.array.items[i]);
            if (!d) continue;
            snprintf(out->deps[out->dep_count], PKG_NAME_MAX, "%s", d);
            out->dep_count++;
        }
    }
    return 0;
}

int repo_load_package_list(const char *server, PackageList *out) {
    pk_packagelist_init(out);

    char *index_url = repo_join_url(server, "packages.json");

    pk_info("Fetching package list...");
    size_t len = 0;
    char *text = fetch_to_string(index_url, &len);
    free(index_url);
    if (!text) return -1;

    char err[128];
    JsonValue *root = json_parse(text, err, sizeof(err));
    free(text);
    if (!root) {
        pk_warn("failed to parse packages.json: %s", err);
        return -1;
    }
    if (!json_is_array(root)) {
        pk_warn("packages.json must contain a JSON array");
        json_free(root);
        return -1;
    }

    for (size_t i = 0; i < root->as.array.count; i++) {
        Package p;
        if (parse_package(root->as.array.items[i], server, &p) == 0) {
            if (repo_find_package(out, p.name)) {
                pk_warn("duplicate package name in index: %s", p.name);
                json_free(root);
                pk_packagelist_free(out);
                pk_packagelist_init(out);
                return -1;
            }
            if (pk_packagelist_push(out, &p) != 0) {
                json_free(root);
                pk_packagelist_free(out);
                pk_packagelist_init(out);
                return -1;
            }
        }
    }

    json_free(root);
    pk_info("Found %zu packages.", out->count);
    return 0;
}

const Package *repo_find_package(const PackageList *list, const char *name) {
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].name, name) == 0) return &list->items[i];
    }
    return NULL;
}

typedef struct {
    const Package **items;
    size_t count;
    size_t cap;
} PtrList;

static void ptrlist_free(PtrList *l) {
    free(l->items);
    l->items = NULL;
    l->count = 0;
    l->cap = 0;
}

static bool ptrlist_has(const PtrList *l, const char *name) {
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->items[i]->name, name) == 0) return true;
    }
    return false;
}

static int ptrlist_add(PtrList *l, const Package *p) {
    if (ptrlist_has(l, p->name)) return 0;
    if (l->count == l->cap) {
        size_t newcap = l->cap ? l->cap * 2 : 32;
        const Package **tmp = realloc(l->items, newcap * sizeof(*tmp));
        if (!tmp) return -1;
        l->items = tmp;
        l->cap = newcap;
    }
    l->items[l->count++] = p;
    return 0;
}

static void ptrlist_remove(PtrList *l, const char *name) {
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->items[i]->name, name) == 0) {
            l->items[i] = l->items[l->count - 1];
            l->count--;
            return;
        }
    }
}

static int visit(const Package *current, const PackageList *list, PtrList *resolved,
                 PtrList *visiting) {
    if (ptrlist_has(resolved, current->name)) return 0;
    if (ptrlist_has(visiting, current->name)) return 0;

    if (ptrlist_add(visiting, current) != 0) return -1;

    for (size_t i = 0; i < current->dep_count; i++) {
        const char *dep_name = current->deps[i];
        const Package *dep = repo_find_package(list, dep_name);
        if (!dep) {
            fprintf(stderr, "error: dependency '%s' not found for package '%s'\n",
                    dep_name, current->name);
            return -1;
        }
        if (visit(dep, list, resolved, visiting) != 0) return -1;
    }

    ptrlist_remove(visiting, current->name);
    if (ptrlist_add(resolved, current) != 0) return -1;
    return 0;
}

int repo_resolve_dependencies(const PackageList *list, const Package *root,
                              PackageList *resolved) {
    pk_packagelist_init(resolved);

    PtrList done = {0};
    PtrList visiting = {0};

    pk_info("Resolving dependencies for package %s...", root->name);
    if (visit(root, list, &done, &visiting) != 0) {
        ptrlist_free(&done);
        ptrlist_free(&visiting);
        pk_packagelist_free(resolved);
        pk_packagelist_init(resolved);
        return -1;
    }

    for (size_t i = 0; i < done.count; i++) {
        if (pk_packagelist_push(resolved, done.items[i]) != 0) {
            ptrlist_free(&done);
            ptrlist_free(&visiting);
            pk_packagelist_free(resolved);
            pk_packagelist_init(resolved);
            return -1;
        }
    }

    for (size_t i = 0; i < root->dep_count; i++) {
        pk_info("Found dependency: %s", root->deps[i]);
    }

    ptrlist_free(&done);
    ptrlist_free(&visiting);
    return 0;
}

int repo_download_package(const Package *pkg, const char *dest_path) {
    pk_info("Downloading %s...", pkg->name);
    return fetch_to_file(pkg->url, dest_path);
}
