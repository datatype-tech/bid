#ifndef BID_LIBRARY_H
#define BID_LIBRARY_H

#include "sema.h"

typedef struct LibraryFunction {
    const char *module;
    const char *name;
    const char *symbol;
    char result;
    const char *params;
} LibraryFunction;

bool library_module(const char *name);
Type *library_namespace(const char *name);
Type *library_type(char code);
Type *iterable_item(Type *type);
const LibraryFunction *library_resolve(Source *source, Type *owner, Expr *call, Type *unknown);
bool library_constant(Type *owner, Expr *expr);

#endif
