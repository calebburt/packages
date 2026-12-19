#define _XOPEN_SOURCE 700
#include "common.h"

#include "archive.h"
#include "json.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    char name[PKG_NAME_MAX];
    char path[PKG_PATH_MAX];
    char deps[PKG_MAX_DEPS][PKG_NAME_MAX];
    size_t dep_count;
    char description[PKG_DESC_MAX];
} IndexEntry;

typedef struct {
    IndexEntry *items;
    size_t count;
    size_t cap;
} Index;

typedef struct {
    char name[PKG_NAME_MAX];
    char target[PKG_PATH_MAX];
} Link;

typedef struct {
    Link items[512];
    size_t count;
} LinkList;

static void usage(void) {
    fprintf(stderr,
        "Usage:\n"
        "  pkgbuild apt  [--list FILE] [--out-dir DIR] [--index FILE] <package...>\n"
        "  pkgbuild deb  [--out-dir DIR] [--index FILE] <file.deb...>\n"
        "  pkgbuild dir  <directory> [--name NAME] [--desc TEXT] [--dep NAME]...\n"
        "                 [--out FILE] [--out-dir DIR] [--index FILE]\n"
        "  pkgbuild add-index <repo-index.json> <package.package>...\n"
        "  pkgbuild [--list FILE] <package...>   (compat: same as 'apt')\n"
        "\n"
        "Commands:\n"
        "  apt        Download Debian packages via apt-get and convert to .package archives\n"
        "  deb        Convert local .deb files to .package archives\n"
        "  dir        Create a .package archive from a directory\n"
        "  add-index  Add package(s) to a repo packages.json using their embedded index.json\n");
}

static int run_cmd(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return -1;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
    return -1;
}

static char *capture_cmd(char *const argv[]) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return NULL;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return NULL;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execvp(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    close(pipefd[1]);

    size_t cap = 256;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        close(pipefd[0]);
        waitpid(pid, NULL, 0);
        return NULL;
    }

    for (;;) {
        if (len + 128 > cap) {
            cap *= 2;
            char *tmp = realloc(buf, cap);
            if (!tmp) {
                free(buf);
                close(pipefd[0]);
                waitpid(pid, NULL, 0);
                return NULL;
            }
            buf = tmp;
        }
        ssize_t r = read(pipefd[0], buf + len, cap - len - 1);
        if (r < 0) {
            free(buf);
            close(pipefd[0]);
            waitpid(pid, NULL, 0);
            return NULL;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(pipefd[0]);
    buf[len] = '\0';

    int status = 0;
    if (waitpid(pid, &status, 0) < 0 || !(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
        free(buf);
        return NULL;
    }

    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
                       buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
        buf[--len] = '\0';
    }
    return buf;
}

static char *shell_quote(const char *s) {
    size_t n = strlen(s);
    size_t cap = n * 4 + 3;
    char *out = malloc(cap);
    if (!out) pk_die("out of memory");
    size_t j = 0;
    out[j++] = '\'';
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\'') {
            const char *rep = "'\\''";
            memcpy(out + j, rep, 4);
            j += 4;
            if (j + 8 > cap) {
                cap *= 2;
                char *t = realloc(out, cap);
                if (!t) pk_die("out of memory");
                out = t;
            }
        } else {
            if (j + 4 > cap) {
                cap *= 2;
                char *t = realloc(out, cap);
                if (!t) pk_die("out of memory");
                out = t;
            }
            out[j++] = s[i];
        }
    }
    out[j++] = '\'';
    out[j] = '\0';
    return out;
}

static char *deb_field(const char *deb_path, const char *field) {
    char *const argv[] = {"dpkg-deb", "-f", (char *)deb_path, (char *)field, NULL};
    char *out = capture_cmd(argv);
    if (!out) out = pk_xstrdup("");
    return out;
}

static bool is_ident_char(char c) {
    return isalnum((unsigned char)c) || c == '+' || c == '.' || c == '-';
}

static void add_dep_unique(IndexEntry *e, const char *name) {
    for (size_t i = 0; i < e->dep_count; i++) {
        if (strcmp(e->deps[i], name) == 0) return;
    }
    if (e->dep_count >= PKG_MAX_DEPS) return;
    snprintf(e->deps[e->dep_count++], PKG_NAME_MAX, "%s", name);
}

static void parse_depends(const char *value, IndexEntry *e) {
    e->dep_count = 0;
    const char *p = value;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (!*p) break;

        const char *start = p;
        while (*p && *p != ',' && *p != '|') p++;

        const char *q = start;
        while (q < p && isspace((unsigned char)*q)) q++;
        const char *tok_start = q;
        while (q < p && is_ident_char(*q)) q++;
        size_t n = (size_t)(q - tok_start);
        if (n > 0 && n < PKG_NAME_MAX) {
            char name[PKG_NAME_MAX];
            memcpy(name, tok_start, n);
            name[n] = '\0';
            add_dep_unique(e, name);
        }

        while (*p && *p != ',') p++;
    }
}

static bool has_prefix(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static bool is_bin_path(const char *rel) {
    return has_prefix(rel, "bin/") || has_prefix(rel, "sbin/") ||
           has_prefix(rel, "usr/bin/") || has_prefix(rel, "usr/sbin/");
}

static bool path_has_lib_component(const char *rel) {
    if (has_prefix(rel, "lib/") || has_prefix(rel, "lib64/")) return true;
    const char *p = rel;
    while ((p = strstr(p, "/lib")) != NULL) {
        char next = p[4];
        if (next == '/' || next == '\0') return true;
        if (strncmp(p, "/lib64/", 7) == 0 || strcmp(p, "/lib64") == 0) return true;
        p++;
    }
    return false;
}

static bool has_shared_lib_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return strstr(name, ".so.") != NULL;
    if (strcmp(dot, ".so") == 0 || strcmp(dot, ".dylib") == 0 || strcmp(dot, ".dll") == 0) return true;
    if (strstr(name, ".so.") != NULL) return true;
    return false;
}

static const char *basename_of(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void linklist_add(LinkList *l, const char *name, const char *target) {
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->items[i].name, name) == 0) return;
    }
    if (l->count >= 512) return;
    snprintf(l->items[l->count].name, sizeof(l->items[l->count].name), "%s", name);
    snprintf(l->items[l->count].target, sizeof(l->items[l->count].target), "%s", target);
    l->count++;
}

static int cmp_link(const void *a, const void *b) {
    const Link *la = (const Link *)a;
    const Link *lb = (const Link *)b;
    return strcmp(la->name, lb->name);
}

static char *resolve_payload_target(const char *abs_path, const char *root_abs) {
    char resolved[PATH_MAX];
    if (!realpath(abs_path, resolved)) return NULL;
    char root_real[PATH_MAX];
    if (!realpath(root_abs, root_real)) return NULL;

    size_t root_len = strlen(root_real);
    if (strncmp(resolved, root_real, root_len) != 0) return NULL;
    if (resolved[root_len] != '/' && resolved[root_len] != '\0') return NULL;

    struct stat st;
    if (stat(resolved, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;

    const char *rel = resolved + root_len;
    if (*rel == '/') rel++;
    return pk_xstrdup(rel);
}

static void scan_dir_recursive(const char *root_abs, const char *abs_dir, LinkList *bins, LinkList *libs) {
    DIR *d = opendir(abs_dir);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;

        char abs_path[PATH_MAX];
        int n = snprintf(abs_path, sizeof(abs_path), "%s/%s", abs_dir, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(abs_path)) continue;

        struct stat lst;
        if (lstat(abs_path, &lst) != 0) continue;
        if (S_ISDIR(lst.st_mode)) {
            scan_dir_recursive(root_abs, abs_path, bins, libs);
            continue;
        }

        size_t root_len = strlen(root_abs);
        if (strncmp(abs_path, root_abs, root_len) != 0) continue;
        const char *rel = abs_path + root_len;
        if (*rel == '/') rel++;
        if (*rel == '\0') continue;

        const char *base = basename_of(rel);

        if (is_bin_path(rel)) {
            struct stat st;
            if (stat(abs_path, &st) == 0 && S_ISREG(st.st_mode) && access(abs_path, X_OK) == 0) {
                char *target = resolve_payload_target(abs_path, root_abs);
                if (target) {
                    linklist_add(bins, base, target);
                    free(target);
                }
            }
        }

        if (path_has_lib_component(rel) && has_shared_lib_ext(base)) {
            char *target = resolve_payload_target(abs_path, root_abs);
            if (target) {
                linklist_add(libs, base, target);
                free(target);
            }
        }
    }

    closedir(d);
}

static char *json_escape(const char *s) {
    size_t n = strlen(s);
    size_t cap = n * 2 + 3;
    char *out = malloc(cap);
    if (!out) pk_die("out of memory");
    size_t j = 0;
    out[j++] = '"';
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            if (j + 3 > cap) {
                cap *= 2;
                char *t = realloc(out, cap);
                if (!t) pk_die("out of memory");
                out = t;
            }
            out[j++] = '\\';
            out[j++] = (char)c;
        } else if (c < 0x20) {
            if (j + 7 > cap) {
                cap *= 2;
                char *t = realloc(out, cap);
                if (!t) pk_die("out of memory");
                out = t;
            }
            j += (size_t)snprintf(out + j, cap - j, "\\u%04x", c);
        } else {
            if (j + 2 > cap) {
                cap *= 2;
                char *t = realloc(out, cap);
                if (!t) pk_die("out of memory");
                out = t;
            }
            out[j++] = (char)c;
        }
    }
    out[j++] = '"';
    out[j] = '\0';
    return out;
}

static char *build_index_json(const char *name, const char *description,
                              const char (*deps)[PKG_NAME_MAX], size_t dep_count) {
    size_t cap = 1024;
    char *buf = malloc(cap);
    if (!buf) pk_die("out of memory");
    size_t len = 0;
    char *nq = json_escape(name ? name : "");
    char *dq = json_escape(description ? description : "");
    len += (size_t)snprintf(buf + len, cap - len, "{\n  \"name\": %s,\n  \"deps\": [\n", nq);
    for (size_t i = 0; i < dep_count; i++) {
        char *dep = json_escape(deps[i]);
        size_t need = strlen(dep) + 16;
        if (len + need + 64 > cap) { cap = (len + need + 64) * 2; char *t = realloc(buf, cap); if (!t) pk_die("out of memory"); buf = t; }
        len += (size_t)snprintf(buf + len, cap - len, "    %s%s\n", dep, (i + 1 < dep_count) ? "," : "");
        free(dep);
    }
    const char *mid = "  ],\n  \"description\": ";
    size_t need = strlen(mid) + strlen(dq) + 8;
    if (len + need > cap) { cap = len + need + 64; char *t = realloc(buf, cap); if (!t) pk_die("out of memory"); buf = t; }
    len += (size_t)snprintf(buf + len, cap - len, "%s%s\n}\n", mid, dq);
    free(nq);
    free(dq);
    return buf;
}

static char *build_info_json(const LinkList *bins, const LinkList *libs) {
    size_t cap = 4096;
    char *buf = malloc(cap);
    if (!buf) pk_die("out of memory");
    size_t len = 0;
    int n = snprintf(buf, cap, "{\n  \"bin\": [\n");
    len = (size_t)n;

    for (size_t i = 0; i < bins->count; i++) {
        char *nq = json_escape(bins->items[i].name);
        char *tq = json_escape(bins->items[i].target);
        char line[2048];
        snprintf(line, sizeof(line), "    {\"name\": %s, \"target\": %s}%s\n",
                 nq, tq, (i + 1 < bins->count) ? "," : "");
        free(nq);
        free(tq);
        size_t ll = strlen(line);
        if (len + ll + 64 > cap) {
            cap = (len + ll + 64) * 2;
            char *t = realloc(buf, cap);
            if (!t) pk_die("out of memory");
            buf = t;
        }
        memcpy(buf + len, line, ll);
        len += ll;
        buf[len] = '\0';
    }

    const char *mid = "  ],\n  \"lib\": [\n";
    size_t ml = strlen(mid);
    if (len + ml + 64 > cap) {
        cap = (len + ml + 64) * 2;
        char *t = realloc(buf, cap);
        if (!t) pk_die("out of memory");
        buf = t;
    }
    memcpy(buf + len, mid, ml);
    len += ml;
    buf[len] = '\0';

    for (size_t i = 0; i < libs->count; i++) {
        char *nq = json_escape(libs->items[i].name);
        char *tq = json_escape(libs->items[i].target);
        char line[2048];
        snprintf(line, sizeof(line), "    {\"name\": %s, \"target\": %s}%s\n",
                 nq, tq, (i + 1 < libs->count) ? "," : "");
        free(nq);
        free(tq);
        size_t ll = strlen(line);
        if (len + ll + 64 > cap) {
            cap = (len + ll + 64) * 2;
            char *t = realloc(buf, cap);
            if (!t) pk_die("out of memory");
            buf = t;
        }
        memcpy(buf + len, line, ll);
        len += ll;
        buf[len] = '\0';
    }

    const char *end = "  ]\n}\n";
    size_t el = strlen(end);
    if (len + el + 1 > cap) {
        cap = len + el + 1;
        char *t = realloc(buf, cap);
        if (!t) pk_die("out of memory");
        buf = t;
    }
    memcpy(buf + len, end, el + 1);
    return buf;
}


static int write_zip_from_dir(const char *dir, const char *zip_path) {
    char root_abs[PATH_MAX];
    if (!realpath(dir, root_abs)) return -1;

    char zip_abs[PATH_MAX * 2];
    if (zip_path[0] == '/') {
        snprintf(zip_abs, sizeof(zip_abs), "%s", zip_path);
    } else {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd))) return -1;
        int zn = snprintf(zip_abs, sizeof(zip_abs), "%s/%s", cwd, zip_path);
        if (zn < 0 || (size_t)zn >= sizeof(zip_abs)) return -1;
    }

    char *qroot = shell_quote(root_abs);
    char *qzip = shell_quote(zip_abs);
    const char *fmt = "cd %s && find . -type f -print | LC_ALL=C sort | zip -q -X %s -@";
    size_t cmd_len = strlen(fmt) + strlen(qroot) + strlen(qzip) + 1;
    char *cmd = malloc(cmd_len);
    if (!cmd) {
        free(qroot);
        free(qzip);
        return -1;
    }
    snprintf(cmd, cmd_len, fmt, qroot, qzip);
    int rc = system(cmd);
    free(cmd);
    free(qroot);
    free(qzip);
    if (rc != 0) {
        pk_warn("zip command failed for %s", zip_path);
        return -1;
    }
    return 0;
}

static int ends_with(const char *s, const char *suf) {
    size_t ns = strlen(s);
    size_t n = strlen(suf);
    if (n > ns) return 0;
    return memcmp(s + ns - n, suf, n) == 0;
}

static void index_init(Index *idx) {
    idx->items = NULL;
    idx->count = 0;
    idx->cap = 0;
}

static void index_free(Index *idx) {
    free(idx->items);
    idx->items = NULL;
    idx->count = 0;
    idx->cap = 0;
}

static int index_push(Index *idx, const IndexEntry *e) {
    if (idx->count == idx->cap) {
        size_t newcap = idx->cap ? idx->cap * 2 : 64;
        IndexEntry *tmp = realloc(idx->items, newcap * sizeof(*tmp));
        if (!tmp) return -1;
        idx->items = tmp;
        idx->cap = newcap;
    }
    idx->items[idx->count++] = *e;
    return 0;
}

static void index_add_or_replace(Index *idx, const IndexEntry *e) {
    for (size_t i = 0; i < idx->count; i++) {
        if (strcmp(idx->items[i].name, e->name) == 0) {
            idx->items[i] = *e;
            return;
        }
    }
    (void)index_push(idx, e);
}

static int index_load(const char *path, Index *idx) {
    index_init(idx);
    size_t len = 0;
    char *text = pk_read_file(path, &len);
    if (!text) return 0;

    char err[128];
    JsonValue *root = json_parse(text, err, sizeof(err));
    free(text);
    if (!root || !json_is_array(root)) {
        if (root) json_free(root);
        pk_warn("ignoring invalid index %s", path);
        return 0;
    }

    for (size_t i = 0; i < root->as.array.count; i++) {
        const JsonValue *obj = root->as.array.items[i];
        if (!json_is_object(obj)) continue;
        IndexEntry e = {0};
        const char *name = json_string(json_object_get(obj, "name"));
        const char *p = json_string(json_object_get(obj, "path"));
        const char *desc = json_string(json_object_get(obj, "description"));
        const JsonValue *deps = json_object_get(obj, "deps");
        if (!name || !p) continue;
        snprintf(e.name, sizeof(e.name), "%s", name);
        snprintf(e.path, sizeof(e.path), "%s", p);
        snprintf(e.description, sizeof(e.description), "%s", desc ? desc : "");
        if (deps && json_is_array(deps)) {
            for (size_t j = 0; j < deps->as.array.count && e.dep_count < PKG_MAX_DEPS; j++) {
                const char *d = json_string(deps->as.array.items[j]);
                if (d) snprintf(e.deps[e.dep_count++], PKG_NAME_MAX, "%s", d);
            }
        }
        (void)index_push(idx, &e);
    }
    json_free(root);
    return 0;
}

static bool index_has(const Index *idx, const char *name) {
    for (size_t i = 0; i < idx->count; i++) {
        if (strcmp(idx->items[i].name, name) == 0) return true;
    }
    return false;
}

static int index_write(const char *path, Index *idx, bool filter_deps) {
    if (filter_deps) {
        for (size_t i = 0; i < idx->count; i++) {
            size_t w = 0;
            for (size_t j = 0; j < idx->items[i].dep_count; j++) {
                if (index_has(idx, idx->items[i].deps[j])) {
                    if (w != j) memcpy(idx->items[i].deps[w], idx->items[i].deps[j], PKG_NAME_MAX);
                    w++;
                }
            }
            idx->items[i].dep_count = w;
        }
    }
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fputs("[\n", f);
    for (size_t i = 0; i < idx->count; i++) {
        IndexEntry *e = &idx->items[i];
        char *name = json_escape(e->name);
        char *pp = json_escape(e->path);
        char *desc = json_escape(e->description);
        fprintf(f, "    {\n");
        fprintf(f, "        \"name\": %s,\n", name);
        fprintf(f, "        \"path\": %s,\n", pp);
        fprintf(f, "        \"deps\": [\n");
        for (size_t j = 0; j < e->dep_count; j++) {
            char *d = json_escape(e->deps[j]);
            fprintf(f, "            %s%s\n", d, (j + 1 < e->dep_count) ? "," : "");
            free(d);
        }
        fprintf(f, "        ],\n");
        fprintf(f, "        \"description\": %s\n", desc);
        fprintf(f, "    }%s\n", (i + 1 < idx->count) ? "," : "");
        free(name);
        free(pp);
        free(desc);
    }
    fputs("]\n", f);
    if (fclose(f) != 0) return -1;
    return 0;
}

static int read_package_index_entry(const char *package_path, IndexEntry *out) {
    char *const argv[] = {"unzip", "-p", (char *)package_path, "index.json", NULL};
    char *text = capture_cmd(argv);
    if (!text) return -1;

    char err[128];
    JsonValue *root = json_parse(text, err, sizeof(err));
    free(text);
    if (!root || !json_is_object(root)) {
        if (root) json_free(root);
        return -1;
    }

    memset(out, 0, sizeof(*out));
    const char *name = json_string(json_object_get(root, "name"));
    const char *desc = json_string(json_object_get(root, "description"));
    const JsonValue *deps = json_object_get(root, "deps");
    if (!name) { json_free(root); return -1; }

    snprintf(out->name, sizeof(out->name), "%s", name);
    snprintf(out->description, sizeof(out->description), "%s", desc ? desc : "");

    const char *base = basename_of(package_path);
    if (!base || !*base) base = package_path;
    snprintf(out->path, sizeof(out->path), "/%s", base);

    if (deps && json_is_array(deps)) {
        for (size_t i = 0; i < deps->as.array.count && out->dep_count < PKG_MAX_DEPS; i++) {
            const char *d = json_string(deps->as.array.items[i]);
            if (d) snprintf(out->deps[out->dep_count++], PKG_NAME_MAX, "%s", d);
        }
    }
    json_free(root);
    return 0;
}

static int ensure_info_json(const char *root_dir) {
    char info_path[PATH_MAX];
    int n = snprintf(info_path, sizeof(info_path), "%s/info.json", root_dir);
    if (n < 0 || (size_t)n >= sizeof(info_path)) return -1;
    if (pk_file_exists(info_path)) return 0;

    LinkList bins = {0};
    LinkList libs = {0};
    char root_abs[PATH_MAX];
    if (!realpath(root_dir, root_abs)) return -1;
    scan_dir_recursive(root_abs, root_abs, &bins, &libs);
    qsort(bins.items, bins.count, sizeof(bins.items[0]), cmp_link);
    qsort(libs.items, libs.count, sizeof(libs.items[0]), cmp_link);

    char *info_json = build_info_json(&bins, &libs);
    int rc = pk_write_file(info_path, info_json, strlen(info_json));
    free(info_json);
    return rc;
}

static int write_index_json(const char *root_dir, const IndexEntry *e) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s/index.json", root_dir);
    if (n < 0 || (size_t)n >= sizeof(path)) return -1;
    char *json = build_index_json(e->name, e->description, e->deps, e->dep_count);
    int rc = pk_write_file(path, json, strlen(json));
    free(json);
    return rc;
}

static int make_package_from_dir(const char *src_dir, const char *name, const char *description,
                                 char deps[][PKG_NAME_MAX], size_t dep_count,
                                 const char *out_dir, const char *out_file,
                                 IndexEntry *out_entry) {
    if (!pk_is_dir(src_dir)) {
        pk_warn("not a directory: %s", src_dir);
        return -1;
    }

    char tmp_template[] = "/tmp/pkgbuild-XXXXXX";
    char *tmp = mkdtemp(tmp_template);
    if (!tmp) {
        pk_warn("failed to create temp dir");
        return -1;
    }

    char root_dir[PATH_MAX];
    snprintf(root_dir, sizeof(root_dir), "%s/root", tmp);
    if (pk_mkdir_p(root_dir) != 0) {
        rmdir(tmp);
        return -1;
    }

    char *qsrc = shell_quote(src_dir);
    char *qdst = shell_quote(root_dir);
    size_t cmd_len = strlen(qsrc) + strlen(qdst) + 64;
    char *cmd = malloc(cmd_len);
    if (!cmd) {
        free(qsrc);
        free(qdst);
        rmdir(root_dir);
        rmdir(tmp);
        return -1;
    }
    snprintf(cmd, cmd_len, "cp -a %s/. %s/", qsrc, qdst);
    int rc = system(cmd);
    free(cmd);
    free(qsrc);
    free(qdst);
    if (rc != 0) {
        pk_warn("failed to copy directory: %s", src_dir);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        return -1;
    }

    if (ensure_info_json(root_dir) != 0) {
        pk_warn("failed to create info.json for %s", src_dir);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        return -1;
    }

    const char *pkg_name = name;
    char name_buf[PKG_NAME_MAX];
    if (!pkg_name || !*pkg_name) {
        const char *base = basename_of(src_dir);
        if (!base || !*base || strcmp(base, ".") == 0 || strcmp(base, "/") == 0) base = "package";
        snprintf(name_buf, sizeof(name_buf), "%s", base);
        pkg_name = name_buf;
    }

    IndexEntry entry = {0};
    snprintf(entry.name, sizeof(entry.name), "%s", pkg_name);
    snprintf(entry.path, sizeof(entry.path), "/%s.package", pkg_name);
    snprintf(entry.description, sizeof(entry.description), "%s",
             (description && *description) ? description : "");
    for (size_t i = 0; i < dep_count && i < PKG_MAX_DEPS; i++) {
        snprintf(entry.deps[entry.dep_count], PKG_NAME_MAX, "%.*s", PKG_NAME_MAX - 1, deps[i]);
        entry.dep_count++;
    }

    if (write_index_json(root_dir, &entry) != 0) {
        pk_warn("failed to create index.json for %s", src_dir);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        return -1;
    }

    char out_pkg[PATH_MAX];
    if (out_file && *out_file) {
        snprintf(out_pkg, sizeof(out_pkg), "%s", out_file);
    } else {
        const char *od = (out_dir && *out_dir) ? out_dir : ".";
        if (pk_mkdir_p(od) != 0) {
            char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
            run_cmd(rm_argv);
            return -1;
        }
        snprintf(out_pkg, sizeof(out_pkg), "%s/%s.package", od, pkg_name);
    }

    if (write_zip_from_dir(root_dir, out_pkg) != 0) {
        pk_warn("failed to create package archive: %s", out_pkg);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        return -1;
    }

    if (out_entry) *out_entry = entry;

    char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
    run_cmd(rm_argv);
    printf("Built %s\n", out_pkg);
    return 0;
}

static int make_package_from_deb(const char *deb_path, const char *out_dir, IndexEntry *out_entry) {
    char *name = deb_field(deb_path, "Package");
    char *desc_full = deb_field(deb_path, "Description");
    char *depends = deb_field(deb_path, "Depends");
    if (!name || name[0] == '\0') {
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    char *nl = strchr(desc_full, '\n');
    if (nl) *nl = '\0';

    memset(out_entry, 0, sizeof(*out_entry));
    snprintf(out_entry->name, sizeof(out_entry->name), "%s", name);
    snprintf(out_entry->path, sizeof(out_entry->path), "/%s.package", name);
    snprintf(out_entry->description, sizeof(out_entry->description), "%s", desc_full ? desc_full : "");
    parse_depends(depends ? depends : "", out_entry);

    char tmp_template[] = "/tmp/pkgbuild-XXXXXX";
    char *tmp = mkdtemp(tmp_template);
    if (!tmp) {
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    char root_dir[PATH_MAX];
    snprintf(root_dir, sizeof(root_dir), "%s/root", tmp);
    if (pk_mkdir_p(root_dir) != 0) {
        rmdir(tmp);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    char deb_abs[PATH_MAX];
    if (!realpath(deb_path, deb_abs)) {
        rmdir(root_dir);
        rmdir(tmp);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    char *const extract_argv[] = {"dpkg-deb", "-x", deb_abs, root_dir, NULL};
    if (run_cmd(extract_argv) != 0) {
        pk_warn("dpkg-deb -x failed for %s", deb_path);
        rmdir(root_dir);
        rmdir(tmp);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    if (ensure_info_json(root_dir) != 0) {
        pk_warn("failed to generate info.json for %s", deb_path);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    if (write_index_json(root_dir, out_entry) != 0) {
        pk_warn("failed to generate index.json for %s", deb_path);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    if (pk_mkdir_p(out_dir) != 0) {
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    char out_pkg[PATH_MAX];
    snprintf(out_pkg, sizeof(out_pkg), "%s/%s.package", out_dir, name);
    if (write_zip_from_dir(root_dir, out_pkg) != 0) {
        pk_warn("failed to create package archive: %s", out_pkg);
        char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
        run_cmd(rm_argv);
        free(name);
        free(desc_full);
        free(depends);
        return -1;
    }

    char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
    run_cmd(rm_argv);
    printf("Built %s\n", out_pkg);
    free(name);
    free(desc_full);
    free(depends);
    return 0;
}

static int cmd_dir(int argc, char **argv, int start) {
    const char *dir = NULL;
    const char *name = NULL;
    const char *desc = NULL;
    const char *out_file = NULL;
    const char *out_dir = ".";
    const char *index_path = NULL;
    char deps[PKG_MAX_DEPS][PKG_NAME_MAX];
    size_t dep_count = 0;

    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            name = argv[++i];
        } else if (strcmp(argv[i], "--desc") == 0 && i + 1 < argc) {
            desc = argv[++i];
        } else if (strcmp(argv[i], "--dep") == 0 && i + 1 < argc) {
            if (dep_count < PKG_MAX_DEPS) {
                snprintf(deps[dep_count], PKG_NAME_MAX, "%s", argv[i + 1]);
                dep_count++;
            }
            i++;
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out_file = argv[++i];
        } else if (strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (strcmp(argv[i], "--index") == 0 && i + 1 < argc) {
            index_path = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 2;
        } else if (!dir) {
            dir = argv[i];
        } else {
            fprintf(stderr, "unexpected argument: %s\n", argv[i]);
            return 2;
        }
    }

    if (!dir) {
        fprintf(stderr, "Usage: pkgbuild dir <directory> [--name NAME] [--desc TEXT] [--dep NAME] [--out FILE] [--out-dir DIR] [--index FILE]\n");
        return 2;
    }

    IndexEntry entry;
    if (make_package_from_dir(dir, name, desc, deps, dep_count, out_dir, out_file, &entry) != 0) return 1;

    if (index_path) {
        Index idx;
        index_load(index_path, &idx);
        index_add_or_replace(&idx, &entry);
        if (index_write(index_path, &idx, false) != 0) {
            pk_warn("failed to write index: %s", index_path);
            index_free(&idx);
            return 1;
        }
        printf("Updated %s\n", index_path);
        index_free(&idx);
    }
    return 0;
}

static int cmd_deb(int argc, char **argv, int start) {
    const char *out_dir = "test";
    const char *index_path = NULL;
    const char *files[512];
    size_t file_count = 0;

    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (strcmp(argv[i], "--index") == 0 && i + 1 < argc) {
            index_path = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 2;
        } else {
            if (file_count < 512) files[file_count++] = argv[i];
        }
    }

    if (file_count == 0) {
        fprintf(stderr, "Usage: pkgbuild deb [--out-dir DIR] [--index FILE] <file.deb...>\n");
        return 2;
    }

    Index idx;
    index_init(&idx);
    if (index_path) index_load(index_path, &idx);

    int rc = 0;
    for (size_t i = 0; i < file_count; i++) {
        IndexEntry e;
        if (make_package_from_deb(files[i], out_dir, &e) == 0) {
            if (index_path) index_add_or_replace(&idx, &e);
        } else {
            pk_warn("skipping failed deb: %s", files[i]);
            rc = 1;
        }
    }

    if (index_path) {
        if (index_write(index_path, &idx, true) != 0) { index_free(&idx); pk_die("failed to write index: %s", index_path); }
        printf("Wrote %s with %zu packages.\n", index_path, idx.count);
    }
    index_free(&idx);
    return rc;
}

static int cmd_add_index(int argc, char **argv, int start) {
    if (argc - start < 2) {
        fprintf(stderr, "Usage: pkgbuild add-index <repo-index.json> <package.package>...\n");
        return 2;
    }

    const char *index_path = argv[start];
    Index idx;
    index_load(index_path, &idx);

    int rc = 0;
    for (int i = start + 1; i < argc; i++) {
        IndexEntry e;
        if (read_package_index_entry(argv[i], &e) != 0) {
            pk_warn("failed to read index.json from %s", argv[i]);
            rc = 1;
            continue;
        }
        index_add_or_replace(&idx, &e);
        printf("Added %s\n", e.name);
    }

    if (index_write(index_path, &idx, false) != 0) {
        index_free(&idx);
        pk_die("failed to write index: %s", index_path);
    }
    printf("Wrote %s with %zu packages.\n", index_path, idx.count);
    index_free(&idx);
    return rc;
}

static int cmd_apt(int argc, char **argv, int start) {
    const char *list_file = NULL;
    const char *out_dir = "test";
    const char *index_path = "test/packages.json";
    const char *pkgs[256];
    size_t pkg_count = 0;

    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--list") == 0 && i + 1 < argc) {
            list_file = argv[++i];
        } else if (strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (strcmp(argv[i], "--index") == 0 && i + 1 < argc) {
            index_path = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 2;
        } else {
            if (pkg_count < 256) pkgs[pkg_count++] = argv[i];
        }
    }

    char *list_names[512];
    size_t list_name_count = 0;
    if (list_file) {
        size_t len = 0;
        char *text = pk_read_file(list_file, &len);
        if (!text) pk_die("failed to read list file: %s", list_file);
        char *p = text;
        while (*p && list_name_count < 512) {
            char *line = p;
            char *nl = strchr(p, '\n');
            if (nl) { *nl = '\0'; p = nl + 1; } else { p += strlen(p); }
            char *hash = strchr(line, '#');
            if (hash) *hash = '\0';
            while (*line && isspace((unsigned char)*line)) line++;
            char *end = line + strlen(line);
            while (end > line && isspace((unsigned char)end[-1])) { end--; *end = '\0'; }
            if (*line) list_names[list_name_count++] = pk_xstrdup(line);
        }
        free(text);
    }

    const char *all[768];
    size_t all_count = 0;
    for (size_t i = 0; i < pkg_count && all_count < 768; i++) all[all_count++] = pkgs[i];
    for (size_t i = 0; i < list_name_count && all_count < 768; i++) all[all_count++] = list_names[i];

    const char *uniq[768];
    size_t uniq_count = 0;
    for (size_t i = 0; i < all_count; i++) {
        bool seen = false;
        for (size_t j = 0; j < uniq_count; j++) {
            if (strcmp(uniq[j], all[i]) == 0) { seen = true; break; }
        }
        if (!seen) uniq[uniq_count++] = all[i];
    }

    if (uniq_count == 0) {
        fprintf(stderr, "Usage: pkgbuild apt [--list FILE] [--out-dir DIR] [--index FILE] <package...>\n");
        for (size_t i = 0; i < list_name_count; i++) free(list_names[i]);
        return 2;
    }

    if (pk_mkdir_p(out_dir) != 0) pk_die("failed to create output directory: %s", out_dir);

    char tmp_template[] = "/tmp/aptimport-XXXXXX";
    char *tmp = mkdtemp(tmp_template);
    if (!tmp) pk_die("failed to create temp dir");

    char deb_dir[PATH_MAX];
    snprintf(deb_dir, sizeof(deb_dir), "%s/debs", tmp);
    if (pk_mkdir_p(deb_dir) != 0) pk_die("failed to create deb dir");

    char optbuf[PATH_MAX + 64];
    int on = snprintf(optbuf, sizeof(optbuf), "Dir::Cache::archives=%s", deb_dir);
    if (on < 0 || (size_t)on >= sizeof(optbuf)) pk_die("path too long");

    char *argv_cmd[512];
    size_t ac = 0;
    argv_cmd[ac++] = "sudo";
    argv_cmd[ac++] = "apt-get";
    argv_cmd[ac++] = "--yes";
    argv_cmd[ac++] = "--download-only";
    argv_cmd[ac++] = "--reinstall";
    argv_cmd[ac++] = "--no-install-recommends";
    argv_cmd[ac++] = "-o";
    argv_cmd[ac++] = optbuf;
    argv_cmd[ac++] = "install";
    for (size_t i = 0; i < uniq_count && ac < 510; i++) argv_cmd[ac++] = (char *)uniq[i];
    argv_cmd[ac] = NULL;

    if (run_cmd(argv_cmd) != 0) {
        for (size_t i = 0; i < list_name_count; i++) free(list_names[i]);
        pk_die("apt-get download failed");
    }

    DIR *d = opendir(deb_dir);
    if (!d) pk_die("failed to open deb dir");

    char *deb_files[1024];
    size_t deb_count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ends_with(ent->d_name, ".deb")) {
            char p[PATH_MAX];
            int pn = snprintf(p, sizeof(p), "%s/%s", deb_dir, ent->d_name);
            if (pn < 0 || (size_t)pn >= sizeof(p)) continue;
            if (deb_count < 1024) deb_files[deb_count++] = pk_xstrdup(p);
        }
    }
    closedir(d);

    if (deb_count == 0) pk_die("APT did not download any .deb files.");

    for (size_t i = 1; i < deb_count; i++) {
        char *key = deb_files[i];
        size_t j = i;
        while (j > 0 && strcmp(deb_files[j - 1], key) > 0) {
            deb_files[j] = deb_files[j - 1];
            j--;
        }
        deb_files[j] = key;
    }

    Index idx;
    index_load(index_path, &idx);

    for (size_t i = 0; i < deb_count; i++) {
        IndexEntry e;
        if (make_package_from_deb(deb_files[i], out_dir, &e) == 0) {
            index_add_or_replace(&idx, &e);
        } else {
            pk_warn("skipping failed deb: %s", deb_files[i]);
        }
        free(deb_files[i]);
    }

    if (index_write(index_path, &idx, true) != 0) { index_free(&idx); pk_die("failed to write index: %s", index_path); }
    printf("Wrote %s with %zu packages.\n", index_path, idx.count);
    index_free(&idx);

    char *const rm_argv[] = {"rm", "-rf", tmp, NULL};
    run_cmd(rm_argv);
    for (size_t i = 0; i < list_name_count; i++) free(list_names[i]);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage();
        return 2;
    }

    if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage();
        return 0;
    }
    if (strcmp(argv[1], "dir") == 0) return cmd_dir(argc, argv, 2);
    if (strcmp(argv[1], "deb") == 0) return cmd_deb(argc, argv, 2);
    if (strcmp(argv[1], "apt") == 0) return cmd_apt(argc, argv, 2);
    if (strcmp(argv[1], "add-index") == 0) return cmd_add_index(argc, argv, 2);

    return cmd_apt(argc, argv, 1);
}
