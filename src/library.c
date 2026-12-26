#include "library.h"

#include <string.h>

/* Descriptors are shared by module calls and receiver syntax. i/I are signed
   32/64-bit C arguments. D accepts both Bid numeric representations. */
#define BID_API(module, name, result, params) \
    {#module, #name, "bid_" #module "_" #name, #result[0], params},
#define BID_ALIAS(module, name, symbol, result, params) \
    {#module, #name, "bid_" #module "_" #symbol, #result[0], params},
static const LibraryFunction functions[] = {
#include "core.def"
#include "thread.def"
#include "ffi.def"
#include "math.def"
#include "text.def"
#include "collections.def"
#include "platform.def"
};
#undef BID_API
#undef BID_ALIAS

#define MODULE(name_) {.name = "std." #name_, .standard = true}
static Type modules[] = {
    MODULE(thread), MODULE(atomic), MODULE(ffi), MODULE(native),
    MODULE(string), MODULE(math), MODULE(collections), MODULE(fs), MODULE(path),
    MODULE(time), MODULE(random), MODULE(json), MODULE(net), MODULE(test), MODULE(process)
};
#undef MODULE

static Type handles[] = {
    {.name = "native library", .handle = 'u'},
    {.name = "future<socket>", .handle = 'N'}, {.name = "future<str>", .handle = 'S'},
    {.name = "future<bool>", .handle = 'B'},
    {.name = "task", .handle = 'p'}, {.name = "atomic", .handle = 'A'},
    {.name = "stream", .handle = 'f'}, {.name = "socket", .handle = 'n'},
    {.name = "json", .handle = 'j'}, {.name = "list<str>", .handle = 'l'},
    {.name = "list<num>", .handle = 'a'}, {.name = "list<double>", .handle = 'r'},
    {.name = "list<bool>", .handle = 't'}, {.name = "map<str,str>", .handle = 'm'},
    {.name = "set<str>", .handle = 'k'}
};

Type *library_namespace(const char *name) {
    if (!strcmp(name, "std")) return &type_std;
    if (!strcmp(name, "std.io")) return &type_io;
    for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); i++) {
        if (!strcmp(modules[i].name, name)) return &modules[i];
    }
    return NULL;
}

bool library_module(const char *name) {
    return library_namespace(name) != NULL;
}

Type *library_type(char code) {
    switch (code) {
        case 'i': case 'I': return &type_num;
        case 'd': case 'D': return &type_double;
        case 'b': return &type_bool;
        case 's': return &type_str;
        case 'v': return &type_void;
    }
    for (size_t i = 0; i < sizeof(handles) / sizeof(*handles); i++) {
        if (handles[i].handle == code) return &handles[i];
    }
    return NULL;
}

Type *iterable_item(Type *type) {
    switch (type->handle) {
        case 'l': case 'm': case 'k': return &type_str;
        case 'a': return &type_num;
        case 'r': return &type_double;
        case 't': return &type_bool;
        default: return type->element;
    }
}

static const char *namespace_name(Type *owner) {
    if (owner == &type_std) return "std";
    if (owner->standard) return owner->name + 4;
    if (owner->handle == 'u') return "ffi";
    if (owner->handle == 'p') return "thread";
    if (owner->handle == 'A') return "atomic";
    if (owner == &type_str) return "string";
    if (owner->handle == 'j') return "json";
    if (owner->handle == 'f') return "io";
    if (owner->handle && strchr("nNSB", owner->handle)) return "net";
    return "collections";
}

const LibraryFunction *library_resolve(Source *source, Type *owner, Expr *call, Type *unknown) {
    const char *module = namespace_name(owner);
    Token name = call->left->token;
    int arity = -1;
    Expr *bad = NULL;
    const char *expected = NULL;
    for (size_t i = 0; i < sizeof(functions) / sizeof(*functions); i++) {
        const LibraryFunction *fn = &functions[i];
        if (strcmp(module, fn->module) || strcmp(fn->name, name.text)) continue;
        const char *params = fn->params;
        if (!owner->standard) {
            if (library_type(*params) != owner) continue;
            params++;
        }
        arity = (int)strlen(params);
        if (call->count != (unsigned)arity) continue;
        Expr *arg = call->right;
        for (; arg; arg = arg->next, params++) {
            if (arg->type == unknown || arg->type == library_type(*params)) continue;
            if (*params == 'D' && arg->type == &type_num) continue;
            if ((*params == 'c' || *params == 'w') && arg->type->callable) continue;
            bad = arg;
            expected = *params == 'c' || *params == 'w' ? "function" : library_type(*params)->name;
            break;
        }
        if (!arg) return fn;
    }
    if (bad) {
        error_at(source, bad->token.at, "'%s' expects %s, got %s", name.text, expected, bad->type->name);
    }
    if (arity >= 0) {
        error_at(source, name.at, "'%s' expects %d arguments, got %u", name.text, arity, call->count);
    }
    error_at(source, name.at, "unknown function or method '%s' on %s", name.text, owner->name);
}

bool library_constant(Type *owner, Expr *expr) {
    if (owner != library_namespace("std.math")) return false;
    const char *name = expr->token.text;
    if (!strcmp(name, "pi") || !strcmp(name, "PI")) expr->real = 3.14159265358979323846;
    else if (!strcmp(name, "e") || !strcmp(name, "E")) expr->real = 2.71828182845904523536;
    else return false;
    expr->kind = EX_LITERAL;
    expr->token.kind = TK_FLOAT;
    return true;
}
