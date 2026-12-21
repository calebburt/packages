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
        "Usage: packages [--root <path>] <command> [args]\n"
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
        "Options:\n"
        "  --root <path>                  Install under an alternate root (system commands only)\n"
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

static int cmd_list_installed(bool system, const char *root) {
    Paths p;
    config_get_paths(&p, root);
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

static int cmd_list_all(const char *server, const char *root) {
    int rc = cmd_list(server);
    puts("--- installed (user) ---");
    cmd_list_installed(false, root);
    puts("--- installed (system) ---");
    cmd_list_installed(true, root);
    return rc;
}

static int cmd_install(const char *server, const char *name, bool system, const char *root) {
    if (system && !root && !config_is_admin()) {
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

    int rc = install_package(pkg, &list, system, root);
    pk_packagelist_free(&list);
    return rc == 0 ? 0 : 1;
}

static int cmd_remove(const char *server, const char *name, bool system, const char *root) {
    (void)server;
    PackageList list;
    pk_packagelist_init(&list);
    int rc = remove_package(name, &list, system, root);
    pk_packagelist_free(&list);
    return rc == 0 ? 0 : 1;
}

static int cmd_autoremove(const char *server, bool system, const char *root) {
    PackageList list;
    if (repo_load_package_list(server, &list) != 0) return 1;
    int rc = autoremove_packages(&list, system, root);
    pk_packagelist_free(&list);
    return rc == 0 ? 0 : 1;
}

static bool is_installed_user(const Paths *p) {
    return pk_is_dir(p->user_install_dir) && pk_is_dir(p->user_bin_dir);
}

static bool is_installed_system(const Paths *p) {
    return pk_is_dir(p->system_install_dir) && pk_is_dir(p->system_bin_dir);
}

static void maybe_warn_setup(const char *root) {
    Paths p;
    config_get_paths(&p, root);
    if (!is_installed_user(&p)) {
        pk_warn("user package directories are not set up (run: packages setup)");
    }
}

static bool is_system_command(const char *cmd) {
    return strcmp(cmd, "install-system") == 0 ||
           strcmp(cmd, "remove-system") == 0 ||
           strcmp(cmd, "list-system") == 0 ||
           strcmp(cmd, "listsystem") == 0 ||
           (strcmp(cmd, "setup") == 0) ||
           strcmp(cmd, "autoremove") == 0;
}

int main(int argc, char **argv) {
    const char *root = NULL;
    char *args[128];
    int nargs = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--root") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Missing value for --root\n");
                return 1;
            }
            root = argv[++i];
        } else if (strncmp(argv[i], "--root=", 7) == 0) {
            root = argv[i] + 7;
        } else {
            if (nargs < (int)(sizeof(args) / sizeof(args[0])) - 1) args[nargs++] = argv[i];
        }
    }
    args[nargs] = NULL;

    if (nargs < 1) {
        usage();
        return 1;
    }

    const char *cmd = args[0];
    if (root && *root && !is_system_command(cmd)) {
        fprintf(stderr, "--root can only be used with system commands (install-system, remove-system, setup --system, autoremove --system, list-system)\n");
        return 1;
    }

    const char *server = config_default_server();
    int rc = 0;

    if (strcmp(cmd, "list") == 0) {
        maybe_warn_setup(root);
        rc = cmd_list(server);
    } else if (strcmp(cmd, "list-installed") == 0) {
        rc = cmd_list_installed(false, root);
    } else if (strcmp(cmd, "list-system") == 0 || strcmp(cmd, "listsystem") == 0) {
        rc = cmd_list_installed(true, root);
    } else if (strcmp(cmd, "list-all") == 0) {
        maybe_warn_setup(root);
        rc = cmd_list_all(server, root);
    } else if (strcmp(cmd, "install") == 0) {
        if (nargs < 2) {
            fprintf(stderr, "Usage: packages install <package_name>\n");
            rc = 1;
        } else {
            maybe_warn_setup(root);
            rc = cmd_install(server, args[1], false, root);
        }
    } else if (strcmp(cmd, "install-system") == 0) {
        if (nargs < 2) {
            fprintf(stderr, "Usage: packages install-system <package_name>\n");
            rc = 1;
        } else {
            Paths p;
            config_get_paths(&p, root);
            if (!is_installed_system(&p)) {
                pk_warn("system package directories are not set up (run: sudo packages setup --system)");
            }
            rc = cmd_install(server, args[1], true, root);
        }
    } else if (strcmp(cmd, "remove") == 0) {
        if (nargs < 2) {
            fprintf(stderr, "Usage: packages remove <package_name>\n");
            rc = 1;
        } else {
            rc = cmd_remove(server, args[1], false, root);
        }
    } else if (strcmp(cmd, "remove-system") == 0) {
        if (nargs < 2) {
            fprintf(stderr, "Usage: packages remove-system <package_name>\n");
            rc = 1;
        } else {
            rc = cmd_remove(server, args[1], true, root);
        }
    } else if (strcmp(cmd, "autoremove") == 0) {
        bool system = (nargs > 1 && (strcmp(args[1], "--system") == 0 || strcmp(args[1], "-s") == 0));
        if (root && !system) {
            fprintf(stderr, "--root can only be used with system commands (use --system)\n");
            rc = 1;
        } else {
            rc = cmd_autoremove(server, system, root);
        }
    } else if (strcmp(cmd, "setup") == 0) {
        bool system = (nargs > 1 && (strcmp(args[1], "--system") == 0 || strcmp(args[1], "-s") == 0));
        if (root && !system) {
            fprintf(stderr, "--root can only be used with system commands (use --system)\n");
            rc = 1;
        } else {
            rc = setup_run(system, root);
        }
    } else if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        usage();
        rc = 0;
    } else {
        fprintf(stderr, "Unknown command: %s\n", cmd);
        usage();
        rc = 1;
    }

    return rc;
}
