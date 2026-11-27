#pragma once

#include <stddef.h>

#define PARSE_OK  0
#define PARSE_ERR -1

typedef struct DirectiveArg {
    const char *str;
    size_t len;
} DirectiveArg;

typedef struct Directive {
    DirectiveArg *args;
    size_t num_args;
} Directive;

int parse_config(const char *config, Directive **out_directives,
                 size_t *out_num_directives);
