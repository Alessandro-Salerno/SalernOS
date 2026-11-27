#pragma once

#include <stdarg.h>
#include <stdio.h>

static inline void log_va(const char *prefix, const char *fmt, va_list args) {
    fputs(prefix, stderr);
    vfprintf(stderr, fmt, args);
    fputc('\n', stderr);
}

__attribute__((format(printf, 1, 2))) static inline void
log_info(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_va("[ i/log ] ", fmt, args);
    va_end(args);
}

__attribute__((format(printf, 1, 2))) static inline void
log_err(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_va("[ i/err ] ", fmt, args);
    va_end(args);
}
