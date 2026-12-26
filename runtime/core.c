#include "runtime.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Block {
    struct Block *next;
    size_t remaining;
    max_align_t data[];
} Block;

typedef struct Cleanup {
    void (*fn)(void *);
    void *data;
    struct Cleanup *next;
} Cleanup;

static _Thread_local Block *blocks;
static _Thread_local Cleanup *cleanups;
static _Thread_local const char *last_error = "";
int bid_argc;
char **bid_argv;

void bid_start(int argc, char **argv) {
    bid_argc = argc;
    bid_argv = argv;
}

void bid_release_arena(void) {
    while (cleanups) {
        Cleanup *current = cleanups;
        cleanups = current->next;
        current->fn(current->data);
    }
    while (blocks) {
        Block *next = blocks->next;
        free(blocks);
        blocks = next;
    }
    last_error = "";
}

/* A callback may re-enter a library before the previous call has returned.
   Each public invocation owns its allocations, error string and cleanup list. */
typedef struct {
    Block *blocks;
    Cleanup *cleanups;
    const char *error;
} LibraryScope;

void *bid_library_enter(void) {
    if (!blocks && !cleanups && !*last_error) return NULL;
    LibraryScope parent = {blocks, cleanups, last_error};
    blocks = NULL;
    cleanups = NULL;
    last_error = "";
    LibraryScope *saved = bid_alloc(sizeof(*saved));
    *saved = parent;
    return saved;
}

void bid_library_leave(void *scope) {
    if (!scope) {
        bid_release_arena();
        return;
    }
    LibraryScope parent = *(LibraryScope *)scope;
    bid_release_arena();
    blocks = parent.blocks;
    cleanups = parent.cleanups;
    last_error = parent.error;
}

void bid_finish(void) {
    bid_release_arena();
    bid_argc = 0;
    bid_argv = NULL;
}

_Noreturn void bid_exhausted(void) {
    fputs("bid: runtime out of memory\n", stderr);
    exit(1);
}

void *bid_alloc(size_t size) {
    size_t unit = sizeof(max_align_t);
    size_t count = size ? (size - 1) / unit + 1 : 1;
    if (!blocks || blocks->remaining < count) {
        size_t capacity = count < 256 ? 256 : count;
        if (capacity > (SIZE_MAX - sizeof(Block)) / unit) bid_exhausted();
        Block *block = calloc(1, sizeof(Block) + capacity * unit);
        if (!block) bid_exhausted();
        block->remaining = capacity;
        block->next = blocks;
        blocks = block;
    }
    blocks->remaining -= count;
    return blocks->data + blocks->remaining;
}

char *bid_copy(const char *text, size_t length) {
    if (length == SIZE_MAX) bid_exhausted();
    char *copy = bid_alloc(length + 1);
    if (length) memcpy(copy, text, length);
    return copy;
}

void bid_cleanup(void (*fn)(void *), void *data) {
    Cleanup *item = bid_alloc(sizeof(*item));
    *item = (Cleanup){fn, data, cleanups};
    cleanups = item;
}

void bid_clear_error(void) {
    last_error = "";
}

void bid_fail(const char *fmt, ...) {
    if (!fmt) fmt = "operation failed";
    va_list args, copy;
    va_start(args, fmt);
    va_copy(copy, args);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n > 0) {
        char *message = bid_alloc((size_t)n + 1);
        vsnprintf(message, (size_t)n + 1, fmt, args);
        last_error = message;
    } else {
        last_error = "operation failed";
    }
    va_end(args);
}

void bid_std_clear_error(void) {
    bid_clear_error();
}

const char *bid_std_error(void) {
    return last_error;
}

int32_t bid_std_ok(void) {
    return !*last_error;
}

int32_t bid_utf8(const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        unsigned char lead = *p++;
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4 ||
            (lead == 0xe0 && *p < 0xa0) || (lead == 0xed && *p >= 0xa0) ||
            (lead == 0xf0 && *p < 0x90) || (lead == 0xf4 && *p >= 0x90)) return 0;
        unsigned rest = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        while (rest--) {
            if ((*p++ & 0xc0) != 0x80) return 0;
        }
    }
    return 1;
}
