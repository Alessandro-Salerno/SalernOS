#include <errno.h>
#include <salernos/syscall_str.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

// mlibc is built without its linux option, so it has no mount() wrapper, and
// <salernos/syscall.h> clashes with <errno.h>
#define SYSCALL_MOUNT 58

static long raw_syscall5(long nr, long a1, long a2, long a3, long a4, long a5) {
    register long r10 asm("r10") = a4;
    register long r8 asm("r8") = a5;
    long ret, err;
    asm volatile("syscall"
                 : "=a"(ret), "=d"(err)
                 : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
                 : "rcx", "r11", "r9", "memory");
    if (err != 0) {
        errno = (int)err;
        return -1;
    }
    return ret;
}

static int do_mount(const char *source, const char *target, const char *type,
                    unsigned long flags) {
    struct syscall_str ssource = {source, strlen(source)};
    struct syscall_str starget = {target, strlen(target)};
    struct syscall_str stype = {type, strlen(type)};
    return (int)raw_syscall5(SYSCALL_MOUNT, (long)&ssource, (long)&starget,
                             (long)&stype, (long)flags, 0);
}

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
    if (do_mount(source, target, type, flags) != 0) {
        fprintf(stderr, "mount: %s on %s: %s\n", source, target,
                strerror(errno));
        return 32;
    }

    return 0;
}
