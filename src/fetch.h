#ifndef PACKAGES_FETCH_H
#define PACKAGES_FETCH_H

#include "common.h"

int fetch_to_file(const char *url, const char *dest_path);
char *fetch_to_string(const char *url, size_t *out_len);

#endif
