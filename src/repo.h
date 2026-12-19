#ifndef PACKAGES_REPO_H
#define PACKAGES_REPO_H

#include "common.h"

int repo_load_package_list(const char *server, PackageList *out);
const Package *repo_find_package(const PackageList *list, const char *name);
int repo_resolve_dependencies(const PackageList *list, const Package *root,
                              PackageList *resolved);
int repo_download_package(const Package *pkg, const char *dest_path);
char *repo_join_url(const char *base, const char *path);

#endif
