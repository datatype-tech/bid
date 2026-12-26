#include "runtime.h"

#include <string.h>
#include <stdlib.h>

/* The frontend selects the accessors and the element layout statically. Maps
   and sets keep insertion order. Their iterator visits keys, not values. */
typedef union {
    int64_t number;
    double real;
    const char *text;
} Value;

typedef struct {
    Value item;
    const char *value;
} Entry;

typedef struct {
    size_t count;
    size_t capacity;
    Entry *entries;
    int local;
} Collection;

/* Keep the first eight entries in the same allocation as the local header. */
typedef struct {
    Collection list;
    Entry small[8];
} LocalCollection;

static void grow_local(Collection *list, size_t capacity) {
    if (capacity > SIZE_MAX / sizeof(Entry)) bid_exhausted();
    Entry *entries;
    if (list->entries == ((LocalCollection *)list)->small) {
        entries = malloc(capacity * sizeof(*entries));
        if (!entries) bid_exhausted();
        if (list->count) memcpy(entries, list->entries, list->count * sizeof(*entries));
    } else {
        entries = realloc(list->entries, capacity * sizeof(*entries));
        if (!entries) bid_exhausted();
    }
    list->entries = entries;
    list->capacity = capacity;
}

static Entry *append(Collection *list) {
    bid_clear_error();
    if (list->count == INT32_MAX) {
        bid_fail("collection too large");
        return NULL;
    }
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 8;
        if (capacity > SIZE_MAX / sizeof(Entry)) {
            bid_fail("collection too large");
            return NULL;
        }
        if (list->local) {
            grow_local(list, capacity);
        } else {
            Entry *entries = bid_alloc(capacity * sizeof(*entries));
            if (list->count) memcpy(entries, list->entries, list->count * sizeof(*entries));
            list->entries = entries;
            list->capacity = capacity;
        }
    }
    return &list->entries[list->count++];
}

static Entry *at(Collection *list, int64_t index) {
    bid_clear_error();
    if (index < 0 || (size_t)index >= list->count) {
        bid_fail("collection index out of bounds");
        return NULL;
    }
    return &list->entries[index];
}

void *bid_collections_create(void) {
    return bid_alloc(sizeof(Collection));
}

/* Each call frame reuses a local buffer. Strings stay in the thread arena. */
void *bid_local_collection(void **slot) {
    Collection *list = *slot;
    if (!list) {
        LocalCollection *storage = calloc(1, sizeof(*storage));
        if (!storage) bid_exhausted();
        list = &storage->list;
        list->entries = storage->small;
        list->capacity = sizeof(storage->small) / sizeof(storage->small[0]);
        list->local = 1;
        *slot = list;
    }
    list->count = 0;
    return list;
}

void bid_drop_collection(void *handle) {
    Collection *list = handle;
    if (!list) return;
    LocalCollection *storage = (LocalCollection *)list;
    if (list->entries != storage->small) free(list->entries);
    free(storage);
}

void *bid_range_snapshot(void **slot, void *handle) {
    Collection *source = handle;
    Collection *copy = bid_local_collection(slot);
    if (source->count > copy->capacity) grow_local(copy, source->count);
    copy->count = source->count;
    if (copy->count) memcpy(copy->entries, source->entries, copy->count * sizeof(Entry));
    return copy;
}

size_t bid_list_count(void *list) {
    return ((Collection *)list)->count;
}

const char *bid_list_item(void *list, size_t index) {
    return ((Collection *)list)->entries[index].item.text;
}

int32_t bid_collections_length(void *list) {
    return (int32_t)bid_list_count(list);
}

void bid_collections_clear(void *list) {
    ((Collection *)list)->count = 0;
}

void *bid_collections_snapshot(void *handle) {
    Collection *list = handle;
    Collection *copy = bid_collections_create();
    copy->count = copy->capacity = list->count;
    copy->entries = bid_alloc(copy->count * sizeof(Entry));
    if (copy->count) memcpy(copy->entries, list->entries, copy->count * sizeof(Entry));
    return copy;
}

#define LIST_ACCESSORS(name, type, field, fallback) \
    int32_t bid_collections_push_##name(void *list, type item) { \
        Entry *entry = append(list); \
        if (entry) entry->item.field = item; \
        return entry != NULL; \
    } \
    type bid_collections_get_##name(void *list, int64_t index) { \
        Entry *entry = at(list, index); \
        return entry ? entry->item.field : fallback; \
    } \
    int32_t bid_collections_set_##name(void *list, int64_t index, type item) { \
        Entry *entry = at(list, index); \
        if (entry) entry->item.field = item; \
        return entry != NULL; \
    }

LIST_ACCESSORS(str, const char *, text, "")
LIST_ACCESSORS(num, int64_t, number, 0)
LIST_ACCESSORS(real, double, real, 0)
LIST_ACCESSORS(bool, int32_t, number, 0)

static Entry *lookup(Collection *list, const char *key) {
    for (size_t i = 0; i < list->count; i++) {
        if (!strcmp(list->entries[i].item.text, key)) return &list->entries[i];
    }
    return NULL;
}

int32_t bid_collections_has(void *list, const char *key) {
    return lookup(list, key) != NULL;
}

int32_t bid_collections_put(void *list, const char *key, const char *value) {
    bid_clear_error();
    Entry *entry = lookup(list, key);
    if (!entry) entry = append(list);
    if (!entry) return 0;
    *entry = (Entry){.item.text = key, .value = value};
    return 1;
}

int32_t bid_collections_add(void *list, const char *key) {
    return bid_collections_put(list, key, "");
}

const char *bid_collections_get(void *list, const char *key) {
    bid_clear_error();
    Entry *entry = lookup(list, key);
    if (!entry) bid_fail("missing map key '%s'", key);
    return entry ? entry->value : "";
}

int32_t bid_collections_remove(void *handle, const char *key) {
    Collection *list = handle;
    Entry *entry = lookup(list, key);
    if (!entry) return 0;
    list->count--;
    memmove(entry, entry + 1, (list->count - (size_t)(entry - list->entries)) * sizeof(*entry));
    return 1;
}
