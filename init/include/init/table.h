#pragma once

#include <stddef.h>
#include <stdint.h>

#define LOOKUP_FOUND     0
#define LOOKUP_NOT_FOUND -1

#define CONST_TABLE(array)                                                  \
    (Table) {                                                               \
        .entries = array, .num_entries = sizeof(array) / sizeof(TableEntry) \
    }

typedef enum Type {
    TYPE_INT,
    TYPE_STRING,
    TYPE_FUNCTION,
    TYPE_ANY,
    TYPE_UNDEF,
    TYPE_ENTRY,
} Type;

typedef struct TableEntry {
    const char *name;
    Type type;
    union {
        uintmax_t local;
        void *ptr;
    } value;
} TableEntry;

typedef struct Table {
    TableEntry *entries;
    size_t num_entries;
} Table;

int table_lookup(Table *table, const char *name, size_t namelen, Type type,
                 TableEntry *out_entry);
