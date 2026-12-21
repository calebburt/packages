#ifndef PACKAGES_INSTALL_H
#define PACKAGES_INSTALL_H

#include "repo.h"
#include <stdbool.h>

int install_package(const Package *pkg, const PackageList *all, bool system, const char *root);
int remove_package(const char *name, const PackageList *all, bool system, const char *root);
int autoremove_packages(const PackageList *all, bool system, const char *root);

#endif
