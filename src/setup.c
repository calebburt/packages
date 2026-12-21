#include "common.h"
#include "setup.h"

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *home_dir(void) {
    const char *h = getenv("HOME");
    return (h && *h) ? h : NULL;
}

static int shell_rc_path(char *out, size_t out_size) {
    const char *home = home_dir();
    if (!home) return -1;
    const char *shell = getenv("SHELL");
    const char *name = (shell && strstr(shell, "zsh")) ? "/.zshrc" : "/.bashrc";
    int n = snprintf(out, out_size, "%s%s", home, name);
    if (n < 0 || (size_t)n >= out_size) return -1;
    return 0;
}

static int append_line_if_missing(const char *path, const char *marker, const char *line) {
    size_t len = 0;
    char *existing = pk_read_file(path, &len);
    if (existing && strstr(existing, marker)) {
        free(existing);
        return 0;
    }
    free(existing);

    FILE *f = fopen(path, "ab");
    if (!f) return -1;
    fprintf(f, "\n%s\n%s\n", marker, line);
    if (fclose(f) != 0) return -1;
    return 0;
}

static int add_unix_path_var(const char *rc_path, const char *var, const char *dir) {
    char marker[PKG_PATH_MAX + 128];
    char line[PKG_PATH_MAX * 2 + 256];
    snprintf(marker, sizeof(marker), "# Added by packages: %s %s", var, dir);
    snprintf(line, sizeof(line),
        "case \":${%s:-}:\" in *\":%s:\"*) ;; *) export %s=\"%s${%s:+:$%s}\" ;; esac",
        var, dir, var, dir, var, var);
    return append_line_if_missing(rc_path, marker, line);
}

static void ensure_dirs(const char *install_dir, const char *bin_dir, const char *lib_dir) {
    if (pk_mkdir_p(install_dir) != 0) pk_die("failed to create %s", install_dir);
    if (pk_mkdir_p(bin_dir) != 0) pk_die("failed to create %s", bin_dir);
    if (pk_mkdir_p(lib_dir) != 0) pk_die("failed to create %s", lib_dir);
}

#if defined(__APPLE__)
static void try_launchctl_setenv(const char *var, const char *dir) {
    char cmd[PKG_PATH_MAX * 4];
    snprintf(cmd, sizeof(cmd),
        "launchctl setenv %s \"%s${%s:+:$%s}\" >/dev/null 2>&1",
        var, dir, var, var);
    (void)system(cmd);
}
#endif

static int setup_user_unix(const Paths *p) {
    ensure_dirs(p->user_install_dir, p->user_bin_dir, p->user_lib_dir);

    char rc[PKG_PATH_MAX];
    if (shell_rc_path(rc, sizeof(rc)) != 0) {
        pk_warn("could not determine shell rc path");
        return -1;
    }

    if (add_unix_path_var(rc, "PATH", p->user_bin_dir) != 0) return -1;
#if defined(__APPLE__)
    if (add_unix_path_var(rc, "DYLD_LIBRARY_PATH", p->user_lib_dir) != 0) return -1;
    try_launchctl_setenv("PATH", p->user_bin_dir);
    try_launchctl_setenv("DYLD_LIBRARY_PATH", p->user_lib_dir);
#else
    if (add_unix_path_var(rc, "LD_LIBRARY_PATH", p->user_lib_dir) != 0) return -1;
#endif

    pk_info("User directories ready.");
    pk_info("Added PATH/LIB config to %s (restart shell to apply).", rc);
    return 0;
}

static int setup_system_unix(const Paths *p, const char *root) {
    ensure_dirs(p->system_install_dir, p->system_bin_dir, p->system_lib_dir);

#if defined(__APPLE__)
    if (!root) {
        if (access("/etc/paths.d", F_OK) == 0) {
            char cmd[PKG_PATH_MAX * 2];
            snprintf(cmd, sizeof(cmd), "printf '%%s\\n' '%s' > /etc/paths.d/packages", p->system_bin_dir);
            if (system(cmd) != 0) pk_warn("failed to write /etc/paths.d/packages");
        }
        if (add_unix_path_var("/etc/profile", "DYLD_LIBRARY_PATH", p->system_lib_dir) != 0)
            pk_warn("failed to update /etc/profile");
        if (add_unix_path_var("/etc/zprofile", "DYLD_LIBRARY_PATH", p->system_lib_dir) != 0)
            pk_warn("failed to update /etc/zprofile");
        try_launchctl_setenv("DYLD_LIBRARY_PATH", p->system_lib_dir);
    } else {
        pk_info("Root mode: skipped host PATH/launchctl configuration.");
    }
#else
    if (!root) {
        FILE *f = fopen("/etc/ld.so.conf.d/packages.conf", "wb");
        if (f) {
            fprintf(f, "%s\n", p->system_lib_dir);
            fclose(f);
            int rc = system("ldconfig >/dev/null 2>&1");
            if (rc != 0) pk_warn("ldconfig failed (continuing)");
        } else {
            pk_warn("failed to write /etc/ld.so.conf.d/packages.conf (are you root?)");
            return -1;
        }
    } else {
        char conf_dir[PKG_PATH_MAX];
        char conf_path[PKG_PATH_MAX + 32];
        int n1 = snprintf(conf_dir, sizeof(conf_dir), "%s/etc/ld.so.conf.d", root);
        int n2 = snprintf(conf_path, sizeof(conf_path), "%s/packages.conf", conf_dir);
        if (n1 < 0 || (size_t)n1 >= sizeof(conf_dir) || n2 < 0 || (size_t)n2 >= sizeof(conf_path)) {
            pk_warn("root path too long");
            return -1;
        }
        if (pk_mkdir_p(conf_dir) != 0) {
            pk_warn("failed to create %s", conf_dir);
            return -1;
        }
        FILE *f = fopen(conf_path, "wb");
        if (!f) {
            pk_warn("failed to write %s", conf_path);
            return -1;
        }
        fprintf(f, "%s\n", p->system_lib_dir);
        fclose(f);
        pk_info("Root mode: wrote %s (skipped ldconfig).", conf_path);
    }
#endif
    pk_info("System directories ready.");
    return 0;
}

int setup_run(bool system, const char *root) {
    Paths p;
    config_get_paths(&p, root);

    if (system) {
        if (!root && !config_is_admin()) {
            pk_warn("system setup requires administrator/root privileges");
            return 1;
        }
#if defined(_WIN32)
        ensure_dirs(p.system_install_dir, p.system_bin_dir, p.system_lib_dir);
        pk_info("Directories created. On Windows, add %s and %s to the system PATH manually.", p.system_bin_dir, p.system_lib_dir);
        return 0;
#else
        return setup_system_unix(&p, root) == 0 ? 0 : 1;
#endif
    }

#if defined(_WIN32)
    ensure_dirs(p.user_install_dir, p.user_bin_dir, p.user_lib_dir);
    pk_info("Directories created. On Windows, add %s and %s to your user PATH manually.", p.user_bin_dir, p.user_lib_dir);
    return 0;
#else
    (void)root;
    return setup_user_unix(&p) == 0 ? 0 : 1;
#endif
}
