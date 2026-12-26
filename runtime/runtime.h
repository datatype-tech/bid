#ifndef BID_RUNTIME_H
#define BID_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

extern int bid_argc;
extern char **bid_argv;

/* All allocations survive until bid_finish. Cleanup runs in reverse order,
   while the allocations are still valid, including in a JIT invocation. */
_Noreturn void bid_exhausted(void);
void *bid_alloc(size_t size);
void bid_release_arena(void);
void *bid_library_enter(void);
void bid_library_leave(void *scope);
char *bid_copy(const char *text, size_t length);
void bid_cleanup(void (*fn)(void *), void *data);
void bid_clear_error(void);
void bid_fail(const char *fmt, ...);
int32_t bid_utf8(const char *text);

void *bid_collections_create(void);
int32_t bid_collections_push_str(void *list, const char *item);
size_t bid_list_count(void *list);
const char *bid_list_item(void *list, size_t index);

#endif
