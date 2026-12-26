#include "native.h"
#include "native_abi.h"
#include "library.h"

#include <string.h>

typedef struct NativeDecl {
    LibraryFunction function;
    struct NativeDecl *next;
} NativeDecl;

void check_export(Program *program, Token name) {
    if (!native_symbol(name.text)) {
        error_at(program->source, name.at, "invalid or reserved export symbol '%s'", name.text);
    }
    for (NativeDecl *decl = program->native_decls; decl; decl = decl->next) {
        if (!strcmp(decl->function.symbol, name.text)) {
            error_at(program->source, name.at, "export '%s' conflicts with a native import", name.text);
        }
    }
}

static const char *literal(Source *source, Expr *expr) {
    if (expr->kind != EX_LITERAL || expr->token.kind != TK_STRING) {
        error_at(source, expr->token.at, "native symbol and signature must be string literals");
    }
    return expr->token.text;
}

Type *check_native(Program *program, Source *source, Expr *call, Type *unknown) {
    if (strcmp(call->left->token.text, "call") || call->count < 2) {
        error_at(source, call->token.at, "expected std.native.call(symbol, signature, ...)");
    }
    Expr *name = call->right;
    Expr *signature = name->next;
    const char *symbol = literal(source, name);
    if (!native_symbol(symbol)) {
        error_at(source, name->token.at, "invalid or reserved native symbol '%s'", symbol);
    }
    const char *text = literal(source, signature);
    char result, params[NATIVE_MAX_ARGS + 1];
    if (!native_signature(text, &result, params)) {
        error_at(source, signature->token.at, "invalid native signature '%s'", text);
    }
    unsigned count = (unsigned)strlen(params);
    if (call->count - 2 != count) {
        error_at(source, signature->token.at, "native '%s' expects %u arguments, got %u",
                 symbol, count, call->count - 2);
    }
    unsigned i = 0;
    for (Expr *arg = signature->next; arg; arg = arg->next, i++) {
        Type *expected = library_type(params[i]);
        if (arg->type != unknown && arg->type != expected) {
            error_at(source, arg->token.at, "native '%s' argument %u expects %s, got %s",
                     symbol, i + 1, expected->name, arg->type->name);
        }
        if (params[i] == 'i' && arg->known_integer &&
            (arg->integer < INT32_MIN || arg->integer > INT32_MAX)) {
            error_at(source, arg->token.at, "native '%s' argument %u exceeds i32 range", symbol, i + 1);
        }
    }
    if (result == 'I' && !source->compilation->wide) {
        if (source->compilation->automatic) longjmp(source->compilation->on_error, FRONTEND_WIDEN);
        error_at(source, signature->token.at, "native i64 result requires 64-bit num");
    }

    NativeDecl *decl = program->native_decls;
    while (decl && strcmp(decl->function.symbol, symbol)) decl = decl->next;
    if (decl) {
        if (decl->function.result != result || strcmp(decl->function.params, params)) {
            error_at(source, signature->token.at, "conflicting native signature for '%s'", symbol);
        }
    } else {
        decl = allocate(source, sizeof(*decl));
        decl->function = (LibraryFunction){"native", "call", symbol, result,
                                             copy_text(source, params, count)};
        decl->next = program->native_decls;
        program->native_decls = decl;
    }
    call->builtin = BUILTIN_LIBRARY;
    call->library = &decl->function;
    return library_type(result);
}
