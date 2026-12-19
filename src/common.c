#include "common.h"

#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void pk_die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("error: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

void pk_warn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("warning: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

void pk_info(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    fputc('\n', stdout);
    va_end(ap);
}

char *pk_xstrdup(const char *s) {
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (!p) pk_die("out of memory");
    memcpy(p, s, n + 1);
    return p;
}

bool pk_file_exists(const char *path) {
    return access(path, F_OK) == 0;
}

bool pk_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int mkdir_one(const char *path) {
    if (mkdir(path, 0777) == 0) return 0;
    if (errno == EEXIST) return pk_is_dir(path) ? 0 : -1;
    return -1;
}

int pk_mkdir_p(const char *path) {
    char tmp[PKG_PATH_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len + 1);
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir_one(tmp) != 0) return -1;
            *p = '/';
        }
    }
    return mkdir_one(tmp);
}

char *pk_path_join2(const char *a, const char *b) {
    size_t na = strlen(a);
    size_t nb = strlen(b);
    bool need_slash = na > 0 && a[na - 1] != '/';
    size_t n = na + (need_slash ? 1 : 0) + nb;
    char *out = malloc(n + 1);
    if (!out) pk_die("out of memory");
    memcpy(out, a, na);
    size_t off = na;
    if (need_slash) out[off++] = '/';
    memcpy(out + off, b, nb);
    out[off + nb] = '\0';
    return out;
}

char *pk_path_join3(const char *a, const char *b, const char *c) {
    char *ab = pk_path_join2(a, b);
    char *abc = pk_path_join2(ab, c);
    free(ab);
    return abc;
}

char *pk_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); pk_die("out of memory"); }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) { free(buf); return NULL; }
    buf[n] = '\0';
    if (out_len) *out_len = (size_t)n;
    return buf;
}

int pk_write_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t wrote = fwrite(data, 1, len, f);
    if (fclose(f) != 0) return -1;
    return wrote == len ? 0 : -1;
}

void pk_packagelist_init(PackageList *l) {
    l->items = NULL;
    l->count = 0;
    l->cap = 0;
}

void pk_packagelist_free(PackageList *l) {
    free(l->items);
    l->items = NULL;
    l->count = 0;
    l->cap = 0;
}

int pk_packagelist_push(PackageList *l, const Package *p) {
    if (l->count == l->cap) {
        size_t newcap = l->cap ? l->cap * 2 : 64;
        Package *tmp = realloc(l->items, newcap * sizeof(*tmp));
        if (!tmp) return -1;
        l->items = tmp;
        l->cap = newcap;
    }
    l->items[l->count++] = *p;
    return 0;
}
