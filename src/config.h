#ifndef PACKAGES_CONFIG_H
#define PACKAGES_CONFIG_H

#include <stdbool.h>

typedef struct {
    char user_install_dir[1024];
    char user_bin_dir[1024];
    char user_lib_dir[1024];
    char system_install_dir[1024];
    char system_bin_dir[1024];
    char system_lib_dir[1024];
} Paths;

void config_get_paths(Paths *p, const char *root);
bool config_is_admin(void);
const char *config_default_server(void);

#endif
