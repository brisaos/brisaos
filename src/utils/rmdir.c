#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int rmdir_parents(const char *path) {
    char *copy = strdup(path);
    if (!copy) {
        return 1;
    }

    size_t len = strlen(copy);
    while (len > 1 && copy[len - 1] == '/') {
        copy[--len] = '\0';
    }

    while (1) {
        if (rmdir(copy) < 0) {
            fprintf(stderr, "rmdir: failed to remove '%s': %s\n", copy, strerror(errno));
            free(copy);
            return 1;
        }
        char *slash = strrchr(copy, '/');
        while (slash && slash > copy && slash[-1] == '/') {
            slash--;
        }
        if (!slash || slash == copy) {
            break;
        }
        *slash = '\0';
    }

    free(copy);
    return 0;
}

int main(int argc, char **argv) {
    int parents = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-p") == 0) {
            parents = 1;
            idx++;
        } else {
            fprintf(stderr, "rmdir: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (idx >= argc) {
        fprintf(stderr, "Usage: rmdir [-p] DIR...\n");
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (parents) {
            if (rmdir_parents(argv[i]) != 0) {
                rc = 1;
            }
        } else {
            if (rmdir(argv[i]) < 0) {
                fprintf(stderr, "rmdir: failed to remove '%s': %s\n", argv[i], strerror(errno));
                rc = 1;
            }
        }
    }
    return rc;
}
