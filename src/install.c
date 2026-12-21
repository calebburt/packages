#include "common.h"
#include "install.h"

#include "archive.h"
#include "config.h"
#include "json.h"
#include "state.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int make_executable(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    mode_t mode = st.st_mode | S_IXUSR | S_IXGRP | S_IXOTH;
    if (chmod(path, mode) != 0) return -1;
    return 0;
}

static bool path_is_safe_rel(const char *name) {
    if (!name || !*name) return false;
    if (name[0] == '/') return false;
    if (strstr(name, "..") != NULL) return false;
    if (strchr(name, '\\') != NULL) return false;
    return true;
}

static int run_setup_script(const char *package_path, const char *script_rel, bool system) {
    if (!path_is_safe_rel(script_rel)) {
        pk_warn("unsafe setup script path: %s", script_rel);
        return -1;
    }

    char *script = pk_path_join2(package_path, script_rel);
    if (!pk_file_exists(script)) {
        pk_warn("setup script not found: %s", script);
        free(script);
        return -1;
    }

    (void)make_executable(script);
    pk_info("Running %s setup script: %s", system ? "system" : "user", script_rel);

    pid_t pid = fork();
    if (pid < 0) {
        pk_warn("fork failed: %s", strerror(errno));
        free(script);
        return -1;
    }
    if (pid == 0) {
        if (chdir(package_path) != 0) _exit(127);
        setenv("PACKAGES_INSTALL_ROOT", package_path, 1);
        setenv("PACKAGES_INSTALL_MODE", system ? "system" : "user", 1);
        execl(script, script, NULL);
        execl("/bin/sh", "sh", script, NULL);
        _exit(127);
    }
    free(script);

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
    pk_warn("setup script failed (status %d)", status);
    return -1;
}

static int make_symlink(const char *target, const char *link_path) {
    struct stat st;
    if (lstat(link_path, &st) == 0) {
        if (unlink(link_path) != 0) return -1;
    }
    if (symlink(target, link_path) != 0) return -1;
    return 0;
}

static int install_links(const JsonValue *info, const char *key,
                         const char *package_path, const char *dest_dir) {
    const JsonValue *arr = json_object_get(info, key);
    if (!arr) return 0;
    if (!json_is_array(arr)) {
        pk_warn("info.json field '%s' is not an array", key);
        return -1;
    }

    for (size_t i = 0; i < arr->as.array.count; i++) {
        const JsonValue *item = arr->as.array.items[i];
        if (!json_is_object(item)) continue;
        const char *target_rel = json_string(json_object_get(item, "target"));
        const char *name = json_string(json_object_get(item, "name"));
        if (!target_rel || !name) continue;
        if (strchr(name, '/') || strchr(name, '\\')) {
            pk_warn("skipping invalid link name: %s", name);
            continue;
        }

        char *target = pk_path_join2(package_path, target_rel);
        char *link_path = pk_path_join2(dest_dir, name);

        if (pk_mkdir_p(dest_dir) != 0) {
            pk_warn("failed to create dir: %s", dest_dir);
            free(target);
            free(link_path);
            return -1;
        }
        if (make_symlink(target, link_path) != 0) {
            pk_warn("failed to symlink %s -> %s: %s", link_path, target, strerror(errno));
            free(target);
            free(link_path);
            return -1;
        }
        (void)make_executable(link_path);
        free(target);
        free(link_path);
    }
    return 0;
}

static int remove_links(const JsonValue *info, const char *key,
                        const char *package_path, const char *dest_dir) {
    const JsonValue *arr = json_object_get(info, key);
    if (!arr || !json_is_array(arr)) return 0;

    for (size_t i = 0; i < arr->as.array.count; i++) {
        const JsonValue *item = arr->as.array.items[i];
        if (!json_is_object(item)) continue;
        const char *target_rel = json_string(json_object_get(item, "target"));
        const char *name = json_string(json_object_get(item, "name"));
        if (!name || strchr(name, '/') || strchr(name, '\\')) continue;

        char *link_path = pk_path_join2(dest_dir, name);
        struct stat st;
        if (lstat(link_path, &st) == 0) {
            bool should_remove = true;
            if (S_ISLNK(st.st_mode) && target_rel) {
                char buf[PKG_PATH_MAX];
                ssize_t n = readlink(link_path, buf, sizeof(buf) - 1);
                if (n >= 0) {
                    buf[n] = '\0';
                    char *expected = pk_path_join2(package_path, target_rel);
                    should_remove = (strcmp(buf, expected) == 0);
                    free(expected);
                }
            }
            if (should_remove) unlink(link_path);
        }
        free(link_path);
    }
    return 0;
}

static int rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return unlink(path);

    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char *child = pk_path_join2(path, ent->d_name);
        if (rm_rf(child) != 0) rc = -1;
        free(child);
    }
    closedir(d);
    if (rmdir(path) != 0) rc = -1;
    return rc;
}

static int install_one(const Package *pkg, bool system, const char *root) {
    Paths paths;
    config_get_paths(&paths, root);

    const char *install_dir = system ? paths.system_install_dir : paths.user_install_dir;
    const char *bin_dir = system ? paths.system_bin_dir : paths.user_bin_dir;
    const char *lib_dir = system ? paths.system_lib_dir : paths.user_lib_dir;

    pk_info("Installing package %s...", pkg->name);

    if (pk_mkdir_p(install_dir) != 0) { pk_warn("failed to create install dir: %s", install_dir); return -1; }
    if (pk_mkdir_p(bin_dir) != 0) { pk_warn("failed to create bin dir: %s", bin_dir); return -1; }
    if (pk_mkdir_p(lib_dir) != 0) { pk_warn("failed to create lib dir: %s", lib_dir); return -1; }

    char *package_path = pk_path_join2(install_dir, pkg->name);
    if (pk_mkdir_p(package_path) != 0) {
        pk_warn("failed to create package dir: %s", package_path);
        free(package_path);
        return -1;
    }

    char tmp_template[] = "/tmp/packages-XXXXXX";
    char *tmp_dir = mkdtemp(tmp_template);
    if (!tmp_dir) {
        pk_warn("failed to create temp dir: %s", strerror(errno));
        free(package_path);
        return -1;
    }

    char *archive_path = pk_path_join2(tmp_dir, "pkg.package");
    int rc = repo_download_package(pkg, archive_path);
    if (rc != 0) {
        unlink(archive_path);
        free(archive_path);
        rmdir(tmp_dir);
        free(package_path);
        return -1;
    }

    if (archive_extract_zip(archive_path, package_path) != 0) {
        pk_warn("failed to extract package: %s", pkg->name);
        unlink(archive_path);
        free(archive_path);
        rmdir(tmp_dir);
        free(package_path);
        return -1;
    }

    unlink(archive_path);
    free(archive_path);
    rmdir(tmp_dir);

    char *info_path = pk_path_join2(package_path, "info.json");
    size_t info_len = 0;
    char *info_text = pk_read_file(info_path, &info_len);
    if (!info_text) {
        pk_warn("info.json not found in package %s", pkg->name);
        free(info_path);
        free(package_path);
        return -1;
    }

    char err[128];
    JsonValue *info = json_parse(info_text, err, sizeof(err));
    free(info_text);
    if (!info || !json_is_object(info)) {
        pk_warn("invalid info.json for package %s: %s", pkg->name, err[0] ? err : "parse error");
        if (info) json_free(info);
        free(info_path);
        free(package_path);
        return -1;
    }

    int result = 0;
    if (install_links(info, "bin", package_path, bin_dir) != 0) result = -1;
    if (install_links(info, "lib", package_path, lib_dir) != 0) result = -1;

    const char *setup_key = system ? "setup_system" : "setup_user";
    const char *setup_rel = json_string(json_object_get(info, setup_key));
    if (result == 0 && setup_rel && setup_rel[0] != '\0') {
        if (run_setup_script(package_path, setup_rel, system) != 0) result = -1;
    }

    json_free(info);
    free(info_path);
    free(package_path);
    return result;
}

int install_package(const Package *pkg, const PackageList *all, bool system, const char *root) {
    PackageList resolved;
    if (repo_resolve_dependencies(all, pkg, &resolved) != 0) return -1;

    int rc = 0;
    for (size_t i = 0; i < resolved.count; i++) {
        if (install_one(&resolved.items[i], system, root) != 0) {
            rc = -1;
            break;
        }
        bool explicit = (strcmp(resolved.items[i].name, pkg->name) == 0);
        (void)state_mark_installed(system, root, resolved.items[i].name, explicit);
    }

    pk_packagelist_free(&resolved);
    return rc;
}

static int remove_one(const char *name, bool system, const char *root) {
    Paths paths;
    config_get_paths(&paths, root);
    const char *install_dir = system ? paths.system_install_dir : paths.user_install_dir;
    const char *bin_dir = system ? paths.system_bin_dir : paths.user_bin_dir;
    const char *lib_dir = system ? paths.system_lib_dir : paths.user_lib_dir;

    char *package_path = pk_path_join2(install_dir, name);
    if (!pk_is_dir(package_path)) {
        pk_warn("package '%s' is not installed", name);
        free(package_path);
        return -1;
    }

    char *info_path = pk_path_join2(package_path, "info.json");
    size_t len = 0;
    char *text = pk_read_file(info_path, &len);
    if (text) {
        char err[128];
        JsonValue *info = json_parse(text, err, sizeof(err));
        if (info && json_is_object(info)) {
            remove_links(info, "bin", package_path, bin_dir);
            remove_links(info, "lib", package_path, lib_dir);
            json_free(info);
        }
        free(text);
    }
    free(info_path);

    if (rm_rf(package_path) != 0) {
        pk_warn("failed to remove package directory: %s", package_path);
        free(package_path);
        return -1;
    }
    free(package_path);
    (void)state_unmark(system, root, name);
    pk_info("Removed %s", name);
    return 0;
}

int remove_package(const char *name, const PackageList *all, bool system, const char *root) {
    (void)all;
    return remove_one(name, system, root);
}

int autoremove_packages(const PackageList *all, bool system, const char *root) {
    InstalledList installed;
    if (state_load(system, root, &installed) != 0) return -1;

    bool *needed = calloc(installed.count, sizeof(*needed));
    bool *visited = calloc(installed.count, sizeof(*visited));
    if (!needed || !visited) {
        free(needed);
        free(visited);
        state_free(&installed);
        return -1;
    }

    for (size_t i = 0; i < installed.count; i++) {
        if (installed.items[i].explicit) needed[i] = true;
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < installed.count; i++) {
            if (!needed[i] || visited[i]) continue;
            visited[i] = true;
            const Package *pkg = repo_find_package(all, installed.items[i].name);
            if (!pkg) continue;
            for (size_t d = 0; d < pkg->dep_count; d++) {
                for (size_t j = 0; j < installed.count; j++) {
                    if (strcmp(installed.items[j].name, pkg->deps[d]) == 0 && !needed[j]) {
                        needed[j] = true;
                        changed = true;
                    }
                }
            }
        }
    }

    int rc = 0;
    size_t removed = 0;
    for (size_t i = 0; i < installed.count; i++) {
        if (!needed[i]) {
            if (remove_one(installed.items[i].name, system, root) == 0) removed++;
            else rc = -1;
        }
    }
    if (removed == 0) pk_info("Nothing to autoremove.");

    free(needed);
    free(visited);
    state_free(&installed);
    return rc;
}
