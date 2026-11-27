#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

static void usage(FILE *stream) {
    fprintf(stream, "usage: mount [-r] [-o ro|rw] -t type source target\n");
}

static int parse_opts(char *opts, unsigned long *flags) {
    for (char *opt = strtok(opts, ","); opt != NULL; opt = strtok(NULL, ",")) {
        if (strcmp(opt, "ro") == 0) *flags |= MS_RDONLY;
        else if (strcmp(opt, "rw") == 0) *flags &= ~(unsigned long)MS_RDONLY;
        else {
            fprintf(stderr, "mount: unsupported option '%s'\n", opt);
            return -1;
        }
    }

    return 0;
}

int main(int argc, char **argv) {
    unsigned long flags = 0;
    const char *type = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "rt:o:h")) != -1) {
        switch (opt) {
            case 'r':
                flags |= MS_RDONLY;
                break;
            case 't':
                type = optarg;
                break;
            case 'o':
                if (parse_opts(optarg, &flags) != 0) return 1;
                break;
            case 'h':
                usage(stdout);
                return 0;
            default:
                usage(stderr);
                return 1;
        }
    }

    if (type == NULL || argc - optind != 2) {
        usage(stderr);
        return 1;
    }

    const char *source = argv[optind];
    const char *target = argv[optind + 1];
    if (mount(source, target, type, flags, NULL) != 0) {
        fprintf(stderr, "mount: %s on %s: %s\n", source, target,
                strerror(errno));
        return 32;
    }

    return 0;
}
