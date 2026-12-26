#ifndef BID_SOURCE_H
#define BID_SOURCE_H

#include <setjmp.h>
#include "target.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct ArenaBlock ArenaBlock;

enum { FRONTEND_ERROR = 1, FRONTEND_WIDEN };

typedef struct {
    ArenaBlock *blocks;
    jmp_buf on_error;
    bool wide;
    bool narrow;
    bool automatic;
    TargetPlatform target;
    bool shared;
} Compilation;

/* Files keep their own diagnostic locations and share one compilation lifetime. */
typedef struct Source {
    const char *path;
    const char *text;
    Compilation *compilation;
    bool needs_wide;
    struct Source *importer;
    const char *import_at;
} Source;

/* Reads through EOF. Returns NULL on success or a reason on failure. */
const char *read_source(Source *source, bool use_stdin);
void validate_encoding(Source *source);
void *allocate(Source *source, size_t size);
char *copy_text(Source *source, const char *start, size_t size);
char *join(Source *source, const char *left, const char *right);
void free_arena(Compilation *compilation);
_Noreturn void error_at(Source *source, const char *at, const char *format, ...);

#endif
