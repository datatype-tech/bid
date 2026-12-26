#ifndef BID_BACKEND_H
#define BID_BACKEND_H

#include "sema.h"

#include <llvm-c/TargetMachine.h>
#include <stdio.h>

/* The backend owns each module or object buffer until backend_dispose. */
typedef struct NativePart {
    Module *owner;
    LLVMModuleRef ir;
    LLVMMemoryBufferRef bytes;
    char *path;
    struct NativePart *next;
} NativePart;

typedef struct {
    bool incremental;
    TargetPlatform target;
    size_t bitcode_count;
    const char *const *bitcode;
    NativePart *parts;
    LLVMContextRef context;
    LLVMModuleRef module;
    LLVMTargetMachineRef machine;
    unsigned opt_level;
} Backend;

/* Start empty or with a cached context and module. Dispose on every path. */
bool backend_compile(Backend *backend, Program *program, char optimization);
bool backend_write(Backend *backend, FILE *stream, bool object, Cache *cache);
int backend_run(Backend *backend, const char *path, int argc, char **argv);
void backend_dispose(Backend *backend);

#endif
