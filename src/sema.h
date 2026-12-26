#ifndef BID_SEMA_H
#define BID_SEMA_H

#include "module.h"

struct Symbol {
    const char *name;
    Type *type;
    unsigned index; /* Struct field number or unique storage slot. */
    bool is_field;
    Type *field_owner;
    Stmt *private_field;
    bool is_const;
    bool is_self;
    bool by_reference;
    bool boxed;
    bool global;
    bool local_collection;
    bool escapes;
    struct FlowInput *inputs;
    Symbol *pending_next;
    Symbol *local_next;
    Symbol *capture_from;
    Expr *constant;
    Expr *integer_initializer;
    Symbol *next;
};

typedef struct Variant {
    Type *type;
    unsigned tag;
    struct Variant *next;
} Variant;

typedef struct Target {
    Variant *variant;
    Function *fn;
    struct Target *next;
} Target;

typedef struct Dispatch {
    Expr *call;
    Expr *receiver;
    Source *source;
    const char *name;
    Target *targets;
    struct Dispatch *next;
} Dispatch;

typedef struct Parent {
    Type *type;
    unsigned index;
    struct Parent *next;
} Parent;

struct Type {
    const char *name;
    Module *module; /* Namespace returned by a project import. */
    Stmt *decl; /* Non-null for user-defined object types. */
    Stmt *init;
    Type *base;
    Parent *additional;
    unsigned depth;
    Type *method_owner;
    Type *result_value;
    Variant *variants;
    bool complete;
    bool standard;
    char handle; /* Opaque C runtime type. */
    Stmt *callable; /* Each function value has a statically known declaration. */
    Symbol *captures;
    Type *element; /* Array element type, with length part of the static type. */
    unsigned length;
    Symbol *fields;
    unsigned field_count;
    unsigned index;
    Type *next;
};

extern Type type_void, type_num, type_bool, type_str, type_double, type_std, type_io;
extern Type type_byte, type_char, type_null;

struct Function {
    Stmt *decl;
    Stmt *body;
    Symbol **params;
    Type *owner;
    Type *result;
    unsigned index;
    bool exported;
    bool worker;
    bool worker_checked;
    bool checking;
    bool probed;
    bool check_stack;
    bool tail_call;
    Symbol *collections;
    Function *same_decl;
    Function *next;
};

struct Constructor {
    Function *init;
    Constructor *base;
    Constructor *additional;
    Constructor *next;
};

typedef struct {
    Source *source;
    Module *modules;
    Cache *cache;
    struct NativeDecl *native_decls;
    Function *functions;
    Function *entry;
    Dispatch *dispatches;
    Type *objects;
    Type *arrays;
    bool runtime;
    bool guard_recursion;
    unsigned check_depth;
    unsigned symbol_count;
    unsigned function_count;
    unsigned object_count;
} Program;

Program *analyze(Source *source, Module *modules, bool library);
bool is_module(const Type *type);
bool contains_base(Type *tree, Type *base);

#endif
