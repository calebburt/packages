#include "common.h"
#include "config.h"
#include "install.h"
#include "repo.h"
#include "setup.h"
#include "state.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

static void usage(void) {
    fprintf(stderr,
        "Usage: packages <command> [args]\n"
        "Commands:\n"
        "  install <package_name>         Install a package for the current user\n"
        "  install-system <package_name>  Install a package system-wide\n"
        "  remove <package_name>          Remove a user package\n"
        "  remove-system <package_name>   Remove a system package\n"
        "  autoremove [--system]          Remove unused dependency packages\n"
        "  list                           List available packages\n"
        "  list-installed                 List installed user packages\n"
        "  list-system                    List installed system packages\n"
        "  list-all                       List all available and installed packages\n"
        "  setup [--system]               Create install dirs and configure PATH\n"
        "Environment:\n"
        "  PACKAGES_SERVER                Package index base URL (default: http://localhost:8000)\n");
}

static int cmd_list(const char *server) {
    PackageList list;
    if (repo_load_package_list(server, &list) != 0) return 1;
    for (size_t i = 0; i < list.count; i++) {
        puts(list.items[i].name);
    }
    pk_packagelist_free(&list);
    return 0;
}

static int cmd_list_installed(bool system) {
    Paths p;
    config_get_paths(&p);
    const char *dir = system ? p.system_install_dir : p.user_install_dir;

    DIR *d = opendir(dir);
    if (!d) return 0;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char *path = pk_path_join2(dir, ent->d_name);
        if (pk_is_dir(path)) puts(ent->d_name);
        free(path);
    }
    closedir(d);
    return 0;
}

static int cmd_list_all(const char *server) {
    int rc = cmd_list(server);
    puts("--- installed (user) ---");
    cmd_list_installed(false);
    puts("--- installed (system) ---");
    cmd_list_installed(true);
    return rc;
}

static int cmd_install(const char *server, const char *name, bool system) {
    if (system && !config_is_admin()) {
        pk_warn("system install requested but not running as root; continuing anyway");
    }

    PackageList list;
    if (repo_load_package_list(server, &list) != 0) return 1;

    const Package *pkg = repo_find_package(&list, name);
    if (!pkg) {
        fprintf(stderr, "Package '%s' not found.\n", name);
        pk_packagelist_free(&list);
        return 1;
    }

    int rc = install_package(pkg, &list, system);
    pk_packagelist_free(&list);
    return rc == 0 ? 0 : 1;
}

static int cmd_remove(const char *server, const char *name, bool system) {
    (void)server;
    PackageList list;
    pk_packagelist_init(&list);
    int rc = remove_package(name, &list, system);
    pk_packagelist_free(&list);
    return rc == 0 ? 0 : 1;
}

static int cmd_autoremove(const char *server, bool system) {
    PackageList list;
    if (repo_load_package_list(server, &list) != 0) return 1;
    int rc = autoremove_packages(&list, system);
    pk_packagelist_free(&list);
    return rc == 0 ? 0 : 1;
}

static bool is_installed_user(const Paths *p) {
    return pk_is_dir(p->user_install_dir) && pk_is_dir(p->user_bin_dir);
}

static bool is_installed_system(const Paths *p) {
    return pk_is_dir(p->system_install_dir) && pk_is_dir(p->system_bin_dir);
}

static void maybe_warn_setup(void) {
    Paths p;
    config_get_paths(&p);
    if (!is_installed_user(&p)) {
        pk_warn("user package directories are not set up (run: packages setup)");
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage();
        return 1;
    }

    const char *server = config_default_server();
    int rc = 0;

    if (strcmp(argv[1], "list") == 0) {
        maybe_warn_setup();
        rc = cmd_list(server);
    } else if (strcmp(argv[1], "list-installed") == 0) {
        rc = cmd_list_installed(false);
    } else if (strcmp(argv[1], "list-system") == 0 || strcmp(argv[1], "listsystem") == 0) {
        rc = cmd_list_installed(true);
    } else if (strcmp(argv[1], "list-all") == 0) {
        maybe_warn_setup();
        rc = cmd_list_all(server);
    } else if (strcmp(argv[1], "install") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: packages install <package_name>\n");
            rc = 1;
        } else {
            maybe_warn_setup();
            rc = cmd_install(server, argv[2], false);
        }
    } else if (strcmp(argv[1], "install-system") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: packages install-system <package_name>\n");
            rc = 1;
        } else {
            Paths p;
            config_get_paths(&p);
            if (!is_installed_system(&p)) {
                pk_warn("system package directories are not set up (run: sudo packages setup --system)");
            }
            rc = cmd_install(server, argv[2], true);
        }
    } else if (strcmp(argv[1], "remove") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: packages remove <package_name>\n");
            rc = 1;
        } else {
            rc = cmd_remove(server, argv[2], false);
        }
    } else if (strcmp(argv[1], "remove-system") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: packages remove-system <package_name>\n");
            rc = 1;
        } else {
            rc = cmd_remove(server, argv[2], true);
        }
    } else if (strcmp(argv[1], "autoremove") == 0) {
        bool system = (argc > 2 && (strcmp(argv[2], "--system") == 0 || strcmp(argv[2], "-s") == 0));
        rc = cmd_autoremove(server, system);
    } else if (strcmp(argv[1], "setup") == 0) {
        bool system = (argc > 2 && (strcmp(argv[2], "--system") == 0 || strcmp(argv[2], "-s") == 0));
        rc = setup_run(system);
    } else if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        usage();
        rc = 0;
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        usage();
        rc = 1;
    }

    return rc;
}
