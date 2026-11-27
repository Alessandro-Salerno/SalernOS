#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: umount target\n");
        return 1;
    }

    if (umount(argv[1]) != 0) {
        fprintf(stderr, "umount: %s: %s\n", argv[1], strerror(errno));
        return 32;
    }

    return 0;
}
