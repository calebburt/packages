#include "fetch.h"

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

static char *capture_cmd(char *const argv[], size_t *out_len) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return NULL;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return NULL;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipefd[1]);

    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        close(pipefd[0]);
        waitpid(pid, NULL, 0);
        return NULL;
    }

    for (;;) {
        if (len + 1024 > cap) {
            size_t newcap = cap * 2;
            char *tmp = realloc(buf, newcap);
            if (!tmp) {
                free(buf);
                close(pipefd[0]);
                waitpid(pid, NULL, 0);
                return NULL;
            }
            buf = tmp;
            cap = newcap;
        }
        ssize_t r = read(pipefd[0], buf + len, cap - len - 1);
        if (r < 0) {
            free(buf);
            close(pipefd[0]);
            waitpid(pid, NULL, 0);
            return NULL;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(pipefd[0]);
    buf[len] = '\0';

    int status = 0;
    if (waitpid(pid, &status, 0) < 0 || !(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
        free(buf);
        return NULL;
    }
    if (out_len) *out_len = len;
    return buf;
}

int fetch_to_file(const char *url, const char *dest_path) {
    char *const argv[] = {
        "curl", "-fsSL", "-L", "-o", (char *)dest_path, (char *)url, NULL
    };
    if (run_cmd(argv) == 0) return 0;
    pk_warn("download failed: %s", url);
    remove(dest_path);
    return -1;
}

char *fetch_to_string(const char *url, size_t *out_len) {
    char *const argv[] = {
        "curl", "-fsSL", "-L", (char *)url, NULL
    };
    char *out = capture_cmd(argv, out_len);
    if (!out) {
        pk_warn("fetch failed: %s", url);
        return NULL;
    }
    return out;
}
