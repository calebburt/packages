#include "common.h"
#include "archive.h"


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int run_cmd(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

int archive_extract_zip(const char *zip_path, const char *dest_dir) {
    

    char *const tar_argv[] = {
        "bsdtar", "-xf", (char *)zip_path, "-C", (char *)dest_dir, NULL
    };
    if (run_cmd(tar_argv) == 0) return 0;

    char *const unzip_argv[] = {
        "unzip", "-qq", "-o", (char *)zip_path, "-d", (char *)dest_dir, NULL
    };
    if (run_cmd(unzip_argv) == 0) return 0;

    pk_warn("failed to extract archive (need bsdtar or unzip): %s", zip_path);
    return -1;
}
