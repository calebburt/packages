#include "common.h"
#include "config.h"

#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

static const char *home_dir(void) {
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_dir) return pw->pw_dir;
    pk_die("could not determine home directory");
    return NULL;
}

static void set_path(char *dst, size_t dst_size, const char *value) {
    size_t n = strlen(value);
    if (n >= dst_size) pk_die("path too long: %s", value);
    memcpy(dst, value, n + 1);
}

static void set_home_path(char *dst, size_t dst_size, const char *suffix) {
    const char *h = home_dir();
    size_t nh = strlen(h);
    size_t ns = strlen(suffix);
    if (nh + ns >= dst_size) pk_die("path too long");
    memcpy(dst, h, nh);
    memcpy(dst + nh, suffix, ns + 1);
}

static void join_under_root(char *dst, size_t dst_size, const char *root, const char *suffix) {
    size_t nr = strlen(root);
    size_t ns = strlen(suffix);
    if (nr == 0) pk_die("root path is empty");
    if (nr + ns + 2 >= dst_size) pk_die("path too long");

    memcpy(dst, root, nr);
    size_t off = nr;
    while (off > 1 && dst[off - 1] == '/') off--;
    dst[off] = '\0';

    const char *s = suffix;
    if (*s == '/' && off > 0 && dst[off - 1] == '/') s++;
    if (*s != '/' && (off == 0 || dst[off - 1] != '/')) {
        dst[off++] = '/';
        dst[off] = '\0';
    }
    size_t ns2 = strlen(s);
    if (off + ns2 >= dst_size) pk_die("path too long");
    memcpy(dst + off, s, ns2 + 1);
}

static void set_default_paths(Paths *p) {
    memset(p, 0, sizeof(*p));
#if defined(_WIN32)
    const char *userprofile = getenv("USERPROFILE");
    if (!userprofile || !*userprofile) userprofile = "C:\\Users\\Default";
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s\\AppData\\Local\\Packages\\", userprofile);
    set_path(p->user_install_dir, sizeof(p->user_install_dir), tmp);
    snprintf(tmp, sizeof(tmp), "%s\\.bin\\", userprofile);
    set_path(p->user_bin_dir, sizeof(p->user_bin_dir), tmp);
    snprintf(tmp, sizeof(tmp), "%s\\AppData\\Local\\Packages\\lib\\", userprofile);
    set_path(p->user_lib_dir, sizeof(p->user_lib_dir), tmp);

    set_path(p->system_install_dir, sizeof(p->system_install_dir), "C:\\Program Files\\");
    set_path(p->system_bin_dir, sizeof(p->system_bin_dir), "C:\\bin\\");
    set_path(p->system_lib_dir, sizeof(p->system_lib_dir), "C:\\Program Files\\Packages\\lib\\");
#elif defined(__APPLE__)
    set_home_path(p->user_install_dir, sizeof(p->user_install_dir), "/.packages/");
    set_home_path(p->user_bin_dir, sizeof(p->user_bin_dir), "/.local/bin/");
    set_home_path(p->user_lib_dir, sizeof(p->user_lib_dir), "/Library/Packages/lib/");

    set_path(p->system_install_dir, sizeof(p->system_install_dir), "/packages/");
    set_path(p->system_bin_dir, sizeof(p->system_bin_dir), "/usr/local/bin/");
    set_path(p->system_lib_dir, sizeof(p->system_lib_dir), "/usr/local/lib/packages/");
#else
    set_home_path(p->user_install_dir, sizeof(p->user_install_dir), "/.packages/");
    set_home_path(p->user_bin_dir, sizeof(p->user_bin_dir), "/.local/bin/");
    set_home_path(p->user_lib_dir, sizeof(p->user_lib_dir), "/.local/lib/packages/");

    set_path(p->system_install_dir, sizeof(p->system_install_dir), "/packages/");
    set_path(p->system_bin_dir, sizeof(p->system_bin_dir), "/usr/local/bin/");
    set_path(p->system_lib_dir, sizeof(p->system_lib_dir), "/usr/local/lib/packages/");
#endif
}

void config_get_paths(Paths *p, const char *root) {
    set_default_paths(p);
    if (!root || !*root) return;

    Paths rooted;
    memset(&rooted, 0, sizeof(rooted));
    join_under_root(rooted.system_install_dir, sizeof(rooted.system_install_dir), root, p->system_install_dir);
    join_under_root(rooted.system_bin_dir, sizeof(rooted.system_bin_dir), root, p->system_bin_dir);
    join_under_root(rooted.system_lib_dir, sizeof(rooted.system_lib_dir), root, p->system_lib_dir);

    join_under_root(rooted.user_install_dir, sizeof(rooted.user_install_dir), root, p->user_install_dir);
    join_under_root(rooted.user_bin_dir, sizeof(rooted.user_bin_dir), root, p->user_bin_dir);
    join_under_root(rooted.user_lib_dir, sizeof(rooted.user_lib_dir), root, p->user_lib_dir);

    *p = rooted;
}

bool config_is_admin(void) {
#if defined(_WIN32)
    
    return false;
#else
    return geteuid() == 0;
#endif
}

const char *config_default_server(void) {
    const char *s = getenv("PACKAGES_SERVER");
    if (s && *s) return s;
    return "http://localhost:8000";
}
