#ifndef BID_MODULE_H
#define BID_MODULE_H

#include "parser.h"
#include "package.h"

typedef struct Cache Cache;

/* One namespace per source file, linked in dependency-first initialization order. */
struct Module {
    Source *source;
    const char *name;
    Package *package;
    Import *imports;
    Stmt *roots;
    Stmt **declarations;
    size_t mask;
    Symbol *globals;
    Type *type;
    Module *next;
};

Module *load_modules(Source *entry, InputMode mode, const char *root, Cache *cache);
Stmt *module_declaration(Module *module, const char *name);

#endif
