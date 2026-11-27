#include <init/table.h>
#include <string.h>

int table_lookup(Table *table, const char *name, size_t namelen, Type type,
                 TableEntry *out_entry) {
    for (size_t i = 0; i < table->num_entries; i++) {
        TableEntry entry = table->entries[i];

        if (strncmp(name, entry.name, namelen) == 0) {
            if (entry.type == type || type == TYPE_ANY) {
                *out_entry = entry;
                return LOOKUP_FOUND;
            }
        }
    }

    return LOOKUP_NOT_FOUND;
}
