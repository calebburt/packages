#ifndef PACKAGES_STATE_H
#define PACKAGES_STATE_H

#include "common.h"
#include <stdbool.h>

typedef struct {
    char name[PKG_NAME_MAX];
    bool explicit;
} InstalledEntry;

typedef struct {
    InstalledEntry *items;
    size_t count;
    size_t cap;
} InstalledList;

char *state_db_path(bool system, const char *root);
int state_load(bool system, const char *root, InstalledList *out);
int state_save(bool system, const char *root, const InstalledList *list);
int state_mark_installed(bool system, const char *root, const char *name, bool explicit);
int state_unmark(bool system, const char *root, const char *name);
bool state_is_explicit(const InstalledList *list, const char *name);
bool state_has(const InstalledList *list, const char *name);
void state_free(InstalledList *list);

#endif
