#ifndef _SALERNOS_SYSCALL_STR_H
#define _SALERNOS_SYSCALL_STR_H

#include <stddef.h>

// Strings are passed to the kernel with their length, which excludes the NUL
struct syscall_str {
    const char *str;
    size_t      len;
};

#endif
