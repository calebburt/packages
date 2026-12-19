#ifndef PACKAGES_COMMON_H
#define PACKAGES_COMMON_H

#define _XOPEN_SOURCE 700

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define PKG_NAME_MAX 256
#define PKG_PATH_MAX 1024
#define PKG_DESC_MAX 512
#define PKG_MAX_DEPS 64
#define PKG_MAX_PACKAGES 8192

typedef struct {
    char name[PKG_NAME_MAX];
    char url[PKG_PATH_MAX];
    char deps[PKG_MAX_DEPS][PKG_NAME_MAX];
    size_t dep_count;
    char description[PKG_DESC_MAX];
} Package;

typedef struct {
    Package *items;
    size_t count;
    size_t cap;
} PackageList;

void pk_die(const char *fmt, ...);
void pk_warn(const char *fmt, ...);
void pk_info(const char *fmt, ...);
char *pk_xstrdup(const char *s);
int pk_mkdir_p(const char *path);
bool pk_file_exists(const char *path);
bool pk_is_dir(const char *path);
char *pk_path_join2(const char *a, const char *b);
char *pk_path_join3(const char *a, const char *b, const char *c);
char *pk_read_file(const char *path, size_t *out_len);
int pk_write_file(const char *path, const void *data, size_t len);

void pk_packagelist_init(PackageList *l);
void pk_packagelist_free(PackageList *l);
int pk_packagelist_push(PackageList *l, const Package *p);

#endif
