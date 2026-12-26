#include "sema.h"
#include "constant.h"
#include "library.h"
#include "native.h"
#include "worker.h"
#include "memory_plan.h"

#include <stdio.h>
#include <string.h>

Type type_void = {.name = "void"};
Type type_num = {.name = "num"};
Type type_bool = {.name = "bool"};
Type type_str = {.name = "str"};
Type type_double = {.name = "double"};
Type type_byte = {.name = "byte"};
Type type_char = {.name = "char"};
Type type_null = {.name = "null"};
Type type_std = {.name = "std", .standard = true};
Type type_io = {.name = "std.io", .standard = true};
/* An uncalled function has no concrete argument types yet. Still check names,
   arity, scopes and all constraints independent of the missing types. */
static Type unknown = {.name = "unresolved"};

typedef struct Scope {
    Symbol *names;
    struct Scope *parent;
} Scope;

typedef struct Checker {
    Source *source;
    Program *program;
    Module *module;
    Scope *globals;
    Scope *scope;
    Function *function;
    Expr *tail;
    unsigned loops;
    bool *switch_break;
    unsigned call_depth;
    bool deferred;
    bool infer_base;
    bool validation_only;
    bool lazy;
    struct Checker *enclosing; /* Used only while discovering a lambda's free names. */
} Checker;

static Type *check_expr(Checker *c, Expr *expr);
static bool check_stmt(Checker *c, Stmt *stmt);
static Function *specialize(Checker *c, Stmt *fn, Type *owner, Expr *args);
static Type *check_lambda(Checker *c, Stmt *template);
static Type *deferred_result(Checker *c, Stmt *fn, Expr *args);
static bool is_object(Stmt *decl, bool root);

static bool same(const char *a, const char *b) {
    return strcmp(a, b) == 0;
}

bool is_module(const Type *type) {
    return type->standard || type->module;
}

static bool scalar(Type *type) {
    return type != &type_void && !type->handle && !type->result_value && !is_module(type) && !type->decl && !type->element && !type->callable;
}

static bool numeric(Type *type) {
    return type == &type_num || type == &type_double;
}

static bool compatible(Type *a, Type *b) {
    return a == b || a == &unknown || b == &unknown;
}

static Stmt *find_decl(Stmt *list, const char *name) {
    for (Stmt *s = list; s; s = s->next) {
        if (same(s->token.text, name)) {
            return s;
        }
    }
    return NULL;
}

static Stmt *implementation_method(Type **owner, const char *name) {
    for (; *owner; *owner = (*owner)->base) {
        Stmt *member = find_decl((*owner)->decl->body->body, name);
        if (member) return member;
        for (Parent *p = (*owner)->additional; p; p = p->next) {
            Type *parent = p->type;
            member = implementation_method(&parent, name);
            if (member) {
                *owner = parent;
                return member;
            }
        }
    }
    return NULL;
}

static Stmt *find_member(Type *type, const char *name) {
    return implementation_method(&type, name);
}

static Stmt *inherited_member(Type *type, const char *name) {
    Stmt *member = find_member(type->base, name);
    for (Parent *p = type->additional; !member && p; p = p->next) {
        member = find_member(p->type, name);
    }
    return member;
}

static void require_access(Source *source, Stmt *decl, Token use) {
    if (decl && decl->visibility == VIS_PRIVATE && decl->module->source != source) {
        error_at(source, use.at, "'%s' is private to module '%s' (declared in %s)",
                 decl->token.text, decl->module->name, decl->module->source->path);
    }
}

static Stmt *constructor(Type *type) {
    if (!type || type->init) return type ? type->init : NULL;
    Stmt *init = constructor(type->base);
    for (Parent *p = type->additional; p; p = p->next) {
        Stmt *other = constructor(p->type);
        if (!init || (other && other->arity)) init = other;
    }
    return init;
}

static Symbol *lookup(Symbol *symbols, const char *name) {
    for (Symbol *s = symbols; s; s = s->next) {
        if (same(s->name, name)) {
            return s;
        }
    }
    return NULL;
}

static Symbol *resolve(Checker *c, const char *name) {
    for (Scope *scope = c->scope; scope; scope = scope->parent) {
        Symbol *symbol = lookup(scope->names, name);
        if (symbol) {
            if (symbol->constant && scope == c->globals && c->function) {
                Stmt *fn = c->function->decl;
                Stmt *definition = fn->implementation ? fn->implementation : fn;
                if (definition->token.at < symbol->constant->token.at) return NULL;
            }
            return symbol;
        }
    }
    if (!c->function) return NULL;
    Stmt *fn = c->function->decl;
    Type *owner = c->function->owner;
    if (owner && !fn->is_static && (same(name, "this") || (owner->base && same(name, "super")))) {
        Symbol *self = allocate(c->source, sizeof(*self));
        self->name = name;
        self->type = same(name, "super") ? owner->base : owner;
        self->is_const = self->is_self = true;
        return self;
    }
    if (!fn->is_lambda) return NULL;
    Type *env = fn->callable_type;
    if (fn->token.kind == TK_NAME && same(name, fn->token.text)) {
        Symbol *self = allocate(c->source, sizeof(*self));
        self->name = name;
        self->type = env;
        self->is_const = self->is_self = true;
        return self;
    }
    Symbol *capture = lookup(env->captures, name);
    if (capture || !c->enclosing) return capture;
    /* Looking through enclosing lambdas records transitive captures too. */
    Symbol *source = resolve(c->enclosing, name);
    if (!source) return NULL;
    capture = allocate(c->source, sizeof(*capture));
    capture->name = source->name;
    capture->type = source->type;
    capture->capture_from = source;
    capture->constant = source->constant;
    capture->integer_initializer = source->integer_initializer;
    capture->is_const = true;
    if (!is_module(source->type) && !source->constant) capture->index = env->field_count++;
    capture->next = env->captures;
    env->captures = capture;
    return capture;
}

static Symbol *bind(Checker *c, Token token, Type *type, bool constant) {
    if (lookup(c->scope->names, token.text)) {
        error_at(c->source, token.at, "duplicate definition '%s'", token.text);
    }
    Symbol *symbol = allocate(c->source, sizeof(*symbol));
    symbol->name = token.text;
    symbol->type = type;
    symbol->is_const = constant || is_module(type);
    symbol->global = c->scope == c->globals;
    symbol->index = c->program->symbol_count++;
    symbol->next = c->scope->names;
    c->scope->names = symbol;
    return symbol;
}

/* Specializations share tokens, but need independent type and binding results. */
static Expr *clone_expr(Source *source, Expr *expr) {
    Expr *head = NULL;
    Expr **tail = &head;
    for (; expr; expr = expr->next) {
        Expr *copy = allocate(source, sizeof(*copy));
        *copy = *expr;
        copy->left = clone_expr(source, expr->left);
        copy->right = clone_expr(source, expr->right);
        copy->alternative = clone_expr(source, expr->alternative);
        *tail = copy;
        tail = &copy->next;
    }
    return head;
}

static Stmt *clone_body(Source *source, Stmt *stmt) {
    Stmt *head = NULL;
    Stmt **tail = &head;
    for (; stmt; stmt = stmt->next) {
        Stmt *copy = allocate(source, sizeof(*copy));
        *copy = *stmt;
        copy->body = clone_body(source, stmt->body);
        copy->other = clone_body(source, stmt->other);
        copy->init = clone_body(source, stmt->init);
        copy->expr = clone_expr(source, stmt->expr);
        copy->step = clone_expr(source, stmt->step);
        *tail = copy;
        tail = &copy->next;
    }
    return head;
}

static const char *specifier(Checker *c, Type *type) {
    if (type == &type_byte) return "%d";
    if (type == &type_num) {
        return c->source->compilation->wide ? "%lld" : "%d";
    }
    if (type == &type_double) {
        return "%.15g";
    }
    return "%s";
}

/* Only compiler-owned format directives are ever passed to C printf. */
static Type *check_print(Checker *c, Expr *call) {
    call->builtin = BUILTIN_PRINT;
    Expr *first = call->right;
    if (!first) {
        call->format = "";
        return &type_void;
    }
    if (first->kind != EX_LITERAL || first->type != &type_str) {
        if (first->next || !scalar(first->type)) {
            error_at(c->source, first->token.at, "expected a format string literal or one scalar");
        }
        call->format = specifier(c, first->type);
        return &type_void;
    }
    const char *text = first->token.text;
    char *fmt = allocate(c->source, 2 * strlen(text) + 1);
    char *out = fmt;
    Expr *arg = first->next;
    for (const char *p = text; *p; p++) {
        if ((*p == '{' || *p == '}') && p[1] == *p) {
            *out++ = *p++;
        } else if (*p == '{') {
            const char *end = strchr(p, '}');
            if (!end) {
                error_at(c->source, first->token.at, "unclosed format placeholder");
            }
            if (!arg) {
                error_at(c->source, first->token.at, "missing format argument");
            }
            size_t length = (size_t)(end - p - 1);
            Type *allowed[] = {&type_num, &type_double, &type_str, &type_bool,
                               &type_byte, &type_char, &type_null};
            Type *expected = NULL;
            for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
                const char *name = allowed[i]->name;
                if (strlen(name) == length && !strncmp(p + 1, name, length)) {
                    expected = allowed[i];
                    break;
                }
            }
            if (!expected) {
                error_at(c->source, first->token.at, "unknown format placeholder '%.*s'",
                         (int)length, p + 1);
            }
            if (!c->source->compilation->narrow && expected == &type_num && arg->type == &type_double) {
                expected = &type_double;
            }
            if (!compatible(arg->type, expected)) {
                error_at(c->source, arg->token.at,
                         "format placeholder '%s' does not match %s", expected->name, arg->type->name);
            }
            const char *spec = specifier(c, expected);
            memcpy(out, spec, strlen(spec));
            out += strlen(spec);
            arg = arg->next;
            p = end;
        } else if (*p == '}') {
            error_at(c->source, first->token.at, "unmatched '}' in format string");
        } else {
            if (*p == '%') {
                *out++ = '%';
            }
            *out++ = *p;
        }
    }
    if (arg) {
        error_at(c->source, arg->token.at, "too many format arguments");
    }
    call->format = fmt;
    return &type_void;
}

static Type *import_type(Expr *call) {
    call->builtin = BUILTIN_IMPORT;
    if (call->imported) return call->imported->type;
    return library_namespace(call->right->token.text);
}

/* Resolve type paths without evaluating an instance or making an object type
   into a runtime value. Module aliases and nested types share dot syntax. */
static Type *type_path(Checker *c, Expr *base) {
    const char *name = base->token.text;
    Stmt *decl = NULL;
    if (base->kind == EX_NAME) {
        Symbol *symbol = resolve(c, name);
        if (symbol) return symbol->type->module ? symbol->type : NULL;
        decl = module_declaration(c->module, name);
    } else if (base->kind == EX_CALL && base->imported) {
        return base->imported->type;
    } else if (base->kind == EX_MEMBER) {
        Type *parent = type_path(c, base->left);
        if (!parent) return NULL;
        if (parent->module) {
            decl = module_declaration(parent->module, name);
            require_access(c->source, decl, base->token);
            if (decl && decl->symbol && decl->symbol->type->module) return decl->symbol->type;
        } else {
            decl = find_member(parent, name);
            require_access(c->source, decl, base->token);
        }
    }
    return decl ? decl->object : NULL;
}

static Type *function_value(Checker *c, Stmt *fn) {
    if (!fn->callable_type) {
        Type *type = allocate(c->source, sizeof(*type));
        type->name = join(c->source, "fn.", fn->token.text);
        type->callable = fn;
        if (fn->is_lambda) {
            type->index = c->program->object_count++;
            type->next = c->program->objects;
            c->program->objects = type;
        }
        fn->callable_type = type;
    }
    return fn->callable_type;
}

static bool needs_body(Checker *c, Stmt *member, Type *owner, Token use) {
    if (member->body || member->implementation) return false;
    if (c->validation_only) return true;
    error_at(c->source, use.at, "missing implementation for '%s.%s' declared in %s",
             owner->name, member->token.text, member->module->source->path);
}

/* An interface value owns its concrete value. Check the declared shape at
   conversion time, and infer each method's result at its call sites. */
static Type *convert_interface(Checker *c, Expr *expr, Type *interface) {
    Token use = expr->left->token;
    if (expr->count != 1) error_at(c->source, use.at, "interface conversion expects one value");
    Type *actual = expr->right->type;
    if (actual == &unknown) return interface;
    if (actual == interface) {
        expr->builtin = BUILTIN_INTERFACE;
        return interface;
    }
    for (Stmt *method = interface->decl->body->body; method; method = method->next) {
        const char *name = method->token.text;
        Type *owner = actual;
        Stmt *match = NULL;
        if (actual->callable && same(name, "call")) {
            match = actual->callable;
        } else if (actual->decl && !actual->decl->is_interface) {
            match = implementation_method(&owner, name);
            require_access(c->source, match, use);
            if (match && (match->is_static || match->object)) match = NULL;
        }
        if (!match || match->kind != ST_FUNCTION || match->arity != method->arity) {
            error_at(c->source, use.at, "%s does not implement %s.%s with %u parameters",
                     actual->name, interface->name, name, method->arity);
        }
    }
    if (c->deferred || c->validation_only) return interface;
    Variant *variant = interface->variants;
    while (variant && variant->type != actual) variant = variant->next;
    if (!variant) {
        variant = allocate(c->source, sizeof(*variant));
        variant->type = actual;
        variant->next = interface->variants;
        variant->tag = variant->next ? variant->next->tag + 1 : 0;
        interface->variants = variant;
    }
    expr->variant = variant;
    expr->builtin = BUILTIN_INTERFACE;
    c->program->runtime = true;
    return interface;
}

static void add_target(Checker *c, Dispatch *site, Variant *variant) {
    Type *owner = variant->type;
    Stmt *method;
    if (owner->callable) {
        method = owner->callable;
        owner = owner->method_owner;
    } else {
        method = implementation_method(&owner, site->name);
    }
    Token use = site->call->left->token;
    if (owner) needs_body(c, method, owner, use);
    Function *fn = specialize(c, method, owner, site->call->right);
    fn->check_stack = true;
    if (site->targets && site->targets->fn->result != fn->result) {
        error_at(c->source, use.at, "inconsistent return types for interface method '%s'", site->name);
    }
    Target *target = allocate(c->source, sizeof(*target));
    *target = (Target){variant, fn, site->targets};
    site->targets = target;
}

static Type *dispatch(Checker *c, Expr *expr, Type *interface, Expr *receiver, const char *name) {
    Stmt *method = find_member(interface, name);
    Token use = expr->left->token;
    if (!method) error_at(c->source, use.at, "no interface method '%s' on %s", name, interface->name);
    if (method->arity != expr->count) {
        error_at(c->source, use.at, "'%s' expects %u arguments, got %u", name, method->arity, expr->count);
    }
    if (c->deferred || c->validation_only) return &unknown;
    if (!interface->variants) error_at(c->source, use.at, "no concrete value for %s", interface->name);
    Dispatch *site = allocate(c->source, sizeof(*site));
    site->call = expr;
    site->receiver = receiver;
    site->source = c->source;
    site->name = name;
    site->next = c->program->dispatches;
    c->program->dispatches = site;
    /* Later interface conversions can close a cycle after specialization. */
    c->program->guard_recursion = true;
    expr->dispatch = site;
    expr->builtin = BUILTIN_DISPATCH;
    add_target(c, site, interface->variants);
    return site->targets->fn->result;
}

/* Specializing a target can discover more conversions and more call sites. */
static void finish_dispatches(Checker *c) {
    bool changed;
    unsigned rounds = 0;
    do {
        changed = false;
        for (Dispatch *site = c->program->dispatches; site; site = site->next) {
            Checker caller = *c;
            caller.source = site->source;
            for (Variant *v = site->receiver->type->variants; v; v = v->next) {
                Target *t = site->targets;
                while (t && t->variant != v) t = t->next;
                if (t) continue;
                if (rounds >= 128) {
                    error_at(site->source, site->call->token.at, "interface inference too deeply nested");
                }
                add_target(&caller, site, v);
                changed = true;
            }
        }
        rounds++;
    } while (changed);
}

static Type *method_value(Checker *c, Expr *expr, Type *owner, bool is_static) {
    Token use = expr->token;
    if (!owner || !owner->decl || owner->decl->is_interface) {
        error_at(c->source, use.at, "unknown field '%s'", use.text);
    }
    Stmt *fn = implementation_method(&owner, use.text);
    require_access(c->source, fn, use);
    if (!fn || fn->kind != ST_FUNCTION || fn->object || fn->is_static != is_static || fn == owner->init) {
        error_at(c->source, use.at, "unknown field or method '%s'", use.text);
    }
    Type *type = function_value(c, fn);
    type->method_owner = owner;
    if (!is_static) {
        type->field_count = 1;
        c->program->runtime = true;
    }
    return type;
}

/* Only a direct call can reuse this activation and its receiver/environment.
   Check placement even when validating an unused generic function. */
static void check_self_call(Checker *c, Expr *expr, Stmt *decl) {
    Function *fn = c->function;
    if (!fn || fn->decl != decl || !(decl->attributes & ATTR_TAILREC)) return;
    Expr *callee = expr->left;
    bool direct = (callee->kind == EX_NAME && same(callee->token.text, decl->token.text) &&
                   (!callee->symbol || callee->symbol->is_self)) ||
                  (callee->kind == EX_STATIC && decl->is_static) ||
                  (callee->kind == EX_MEMBER && callee->left->symbol && callee->left->symbol->is_self);
    if (!direct || c->tail != expr) {
        error_at(c->source, callee->token.at, "@tailrec requires a direct self call in return position");
    }
    unsigned i = 0;
    for (Expr *arg = expr->right; arg; arg = arg->next, i++) {
        if (!compatible(fn->params[i]->type, arg->type)) {
            error_at(c->source, arg->token.at, "@tailrec cannot change parameter types");
        }
    }
    fn->tail_call = true;
}

static Type *invoke(Checker *c, Expr *expr, Type *callee) {
    if (callee == &unknown) return &unknown;
    if (callee->decl && callee->decl->is_interface) {
        return dispatch(c, expr, callee, expr->left, "call");
    }
    Stmt *fn = callee->callable;
    if (!fn) error_at(c->source, expr->left->token.at, "value of type %s is not callable", callee->name);
    if (expr->count != fn->arity) {
        error_at(c->source, expr->left->token.at, "'%s' expects %u arguments, got %u",
                 fn->token.text, fn->arity, expr->count);
    }
    check_self_call(c, expr, fn);
    if (c->deferred) return deferred_result(c, fn, expr->right);
    expr->builtin = BUILTIN_INVOKE;
    if (callee->method_owner && needs_body(c, fn, callee->method_owner, expr->left->token)) {
        return &unknown;
    }
    expr->target = specialize(c, fn, callee->method_owner, expr->right);
    return expr->target->result;
}

static Constructor *init_steps(Checker *c, Expr *expr, Type *owner) {
    if (!owner) return NULL;
    Token use = expr->left->token;
    require_access(c->source, owner->init, use);
    Constructor *step = allocate(c->source, sizeof(*step));
    step->base = init_steps(c, expr, owner->base);
    Constructor **tail = &step->additional;
    for (Parent *p = owner->additional; p; p = p->next) {
        *tail = init_steps(c, expr, p->type);
        tail = &(*tail)->next;
    }
    if (!c->deferred && owner->init && !needs_body(c, owner->init, owner, use)) {
        Expr *args = owner->init->arity ? expr->right : NULL;
        step->init = specialize(c, owner->init, owner, args);
    }
    return step;
}

static Type *check_constructor(Checker *c, Expr *expr, Type *object) {
    if (!object->complete) {
        error_at(c->source, expr->token.at, "cannot construct incomplete object '%s'", object->name);
    }
    if (object->decl->is_interface) return convert_interface(c, expr, object);
    Stmt *init = constructor(object);
    unsigned expected = init ? init->arity : 0;
    Token name = expr->left->token;
    if (expr->count != expected) {
        error_at(c->source, name.at, "constructor argument count mismatch: expected %u, got %u",
                 expected, expr->count);
    }
    expr->builtin = BUILTIN_CONSTRUCT;
    expr->constructors = init_steps(c, expr, object);
    return object;
}

/* A result takes a stable snapshot of the error right after one evaluation. */
static Type *check_result(Checker *c, Expr *expr) {
    if (expr->count != 1) error_at(c->source, expr->token.at, "result expects one value");
    Type *value = expr->right->type;
    if (value == &unknown) return &unknown;
    c->program->runtime = true;
    expr->builtin = BUILTIN_RESULT;
    for (Type *obj = c->program->objects; obj; obj = obj->next) {
        if (obj->result_value == value) return obj;
    }
    Type *result = allocate(c->source, sizeof(*result));
    result->name = join(c->source, "result.", value->name);
    result->result_value = value;
    result->index = c->program->object_count++;
    result->next = c->program->objects;
    c->program->objects = result;
    const char *names[] = {"value", "ok", "error"};
    Type *types[] = {value, &type_bool, &type_str};
    for (unsigned i = 0; i < 3; i++) {
        Symbol *field = allocate(c->source, sizeof(*field));
        field->name = names[i];
        field->type = types[i];
        field->index = result->field_count++;
        field->is_const = field->is_field = true;
        field->next = result->fields;
        result->fields = field;
    }
    return result;
}

static Type *check_library(Checker *c, Type *owner, Expr *expr) {
    if (owner->standard && same(owner->name, "std.native")) {
        return check_native(c->program, c->source, expr, &unknown);
    }
    expr->library = library_resolve(c->source, owner, expr, &unknown);
    expr->builtin = BUILTIN_LIBRARY;
    c->program->runtime = true;
    bool worker = strchr(expr->library->params, 'w') != NULL;
    if (worker || strchr(expr->library->params, 'c')) {
        Expr *callback = worker ? expr->right : expr->right->next;
        const char *kind = worker ? "worker" : "test";
        if (callback->type != &unknown) {
            Stmt *fn = callback->type->callable;
            if (fn->arity) {
                error_at(c->source, callback->token.at, "%s expects a zero-argument function", kind);
            }
            Type *owner_type = callback->type->method_owner;
            if (!c->deferred && !(owner_type && needs_body(c, fn, owner_type, callback->token))) {
                expr->target = specialize(c, fn, owner_type, NULL);
                Type *expected = worker ? &type_num : &type_bool;
                if (!compatible(expr->target->result, expected)) {
                    error_at(c->source, callback->token.at, "%s must return %s", kind, expected->name);
                }
                if (worker) expr->target->worker = true;
            }
        }
    }
    return library_type(expr->library->result);
}

static Type *check_call(Checker *c, Expr *expr) {
    Expr *callee = expr->left;
    Token name = callee->token;
    for (Expr *arg = expr->right; arg; arg = arg->next) {
        Type *type = check_expr(c, arg);
        if (type == &type_void || is_module(type)) {
            error_at(c->source, arg->token.at, "invalid argument of type %s", type->name);
        }
    }
    if (expr->annotation_call) {
        Type *path = callee->left ? type_path(c, callee->left) : NULL;
        Stmt *handler = NULL;
        if (path && path->decl) {
            handler = find_member(path, name.text);
            callee->kind = EX_STATIC;
        } else if (path && path->module) {
            handler = module_declaration(path->module, name.text);
        } else if (!callee->left && !resolve(c, name.text)) {
            handler = module_declaration(c->module, name.text);
        }
        require_access(c->source, handler, name);
        if (!handler || !handler->is_annotation) {
            error_at(c->source, name.at, "'%s' is not registered with @annotation", name.text);
        }
    }
    if (callee->kind == EX_NAME && same(name.text, "import")) {
        return import_type(expr);
    }
    Type *owner = NULL;
    Stmt *decl = NULL;
    if (callee->kind == EX_NAME) {
        if (same(name.text, "main")) {
            error_at(c->source, name.at, "main cannot be called");
        }
        if (resolve(c, name.text)) {
            return invoke(c, expr, check_expr(c, callee));
        }
        decl = module_declaration(c->module, name.text);
        if (!decl && (same(name.text, "byte") || same(name.text, "char"))) {
            if (expr->count != 1 || !compatible(expr->right->type, &type_num)) {
                error_at(c->source, name.at, "'%s' expects one num argument", name.text);
            }
            expr->builtin = BUILTIN_CAST;
            return same(name.text, "byte") ? &type_byte : &type_char;
        }
        if (!decl && (same(name.text, "double") || same(name.text, "num"))) {
            Type *arg = expr->right ? expr->right->type : &unknown;
            bool code = same(name.text, "num") && (arg == &type_byte || arg == &type_char);
            if (expr->count != 1 || (arg != &unknown && !numeric(arg) && !code)) {
                error_at(c->source, name.at, "'%s' expects one numeric argument", name.text);
            }
            expr->builtin = BUILTIN_CAST;
            return same(name.text, "double") ? &type_double : &type_num;
        }
        if (decl && !decl->object && decl->kind == ST_FUNCTION && is_object(decl, true)) {
            error_at(c->source, name.at, "object '%s' must be declared before initialization", name.text);
        }
        if (!decl && same(name.text, "print")) {
            return check_print(c, expr);
        }
    } else if (callee->kind == EX_MEMBER || callee->kind == EX_STATIC) {
        Expr *base = callee->left;
        bool is_static = callee->kind == EX_STATIC;
        Type *path = type_path(c, base);
        if (is_static) {
            if (!path || !path->decl) {
                error_at(c->source, base->token.at, "expected an object type before '::'");
            }
            owner = path;
        } else if (path && path->decl) {
            Stmt *member = find_member(path, name.text);
            require_access(c->source, member, name);
            if (member && member->object) return check_constructor(c, expr, member->object);
            if (member && member->is_static) {
                error_at(c->source, name.at, "use '::' to call '%s'", name.text);
            }
            error_at(c->source, name.at, "expected nested object or instance of '%s'", path->name);
        } else {
            owner = check_expr(c, base);
            if (owner == &unknown) return &unknown;
            if (owner == &type_std && same(name.text, "result")) return check_result(c, expr);
            if (owner == &type_io && same(name.text, "printf")) {
                return check_print(c, expr);
            }
            if ((owner == &type_str && same(name.text, "echo")) ||
                ((owner == &type_str || owner->element) && same(name.text, "length"))) {
                if (expr->count) {
                    error_at(c->source, name.at, "'%s' expects no arguments", name.text);
                }
                if (same(name.text, "echo")) {
                    expr->builtin = BUILTIN_ECHO;
                    return &type_void;
                }
                expr->builtin = BUILTIN_LENGTH;
                return &type_num;
            }
            if (owner->standard || owner->handle || owner == &type_str) {
                return check_library(c, owner, expr);
            }
        }
        if (owner->module) {
            decl = module_declaration(owner->module, name.text);
            require_access(c->source, decl, name);
            if (!decl) {
                error_at(c->source, name.at, "module '%s' has no member '%s'", owner->name, name.text);
            }
            if (decl->kind != ST_FUNCTION) return invoke(c, expr, check_expr(c, callee));
            owner = NULL;
        } else if (owner->result_value && !is_static) {
            callee->symbol = lookup(owner->fields, name.text);
            if (callee->symbol) {
                callee->type = callee->symbol->type;
                return invoke(c, expr, callee->type);
            }
        } else if (owner->decl) {
            if (owner->decl->is_interface && !is_static) {
                return dispatch(c, expr, owner, base, name.text);
            }
            decl = implementation_method(&owner, name.text);
            require_access(c->source, decl, name);
            if (decl && decl->kind == ST_VAR && !is_static) {
                if (!decl->symbol) error_at(c->source, name.at, "field '%s' is not initialized", name.text);
                callee->symbol = decl->symbol;
                callee->type = decl->symbol->type;
                return invoke(c, expr, callee->type);
            }
            if (decl && decl->object) {
                error_at(c->source, name.at, "construct nested objects through '%s'", decl->object->name);
            }
            if (decl && decl == owner->init) {
                error_at(c->source, name.at, "init is called only during construction");
            }
            if (decl && decl->is_static != is_static) {
                error_at(c->source, name.at, "use '%s' to call '%s'", is_static ? "." : "::", name.text);
            }
        }
    } else {
        return invoke(c, expr, check_expr(c, callee));
    }
    if (!decl || decl->kind != ST_FUNCTION) {
        error_at(c->source, name.at, "unknown function or method '%s'", name.text);
    }
    if (decl->object) return check_constructor(c, expr, decl->object);
    if (expr->count != decl->arity) {
        error_at(c->source, name.at, "'%s' expects %u arguments, got %u",
                 name.text, decl->arity, expr->count);
    }
    check_self_call(c, expr, decl);
    if (c->deferred) return deferred_result(c, decl, expr->right);
    if (owner && needs_body(c, decl, owner, name)) return &unknown;
    expr->target = specialize(c, decl, owner, expr->right);
    return expr->target->result;
}

static Type *check_update(Checker *c, Expr *expr) {
    Expr *lhs = expr->left;
    if (!c->function) {
        error_at(c->source, expr->token.at, "assignment requires a function body");
    }
    Type *owner = c->function->owner;
    bool in_init = owner && c->function->decl == owner->init;
    if (in_init && lhs->kind == EX_NAME && !resolve(c, lhs->token.text)) {
        error_at(c->source, lhs->token.at, "unknown field in init: %s", lhs->token.text);
    }
    Type *type = check_expr(c, lhs);
    /* Preserve the original constructor shorthand: in init(value), the target
       of 'value = value' is the field and the source is the parameter. */
    if (in_init && lhs->kind == EX_NAME && expr->token.kind == '=') {
        Symbol *field = lookup(owner->fields, lhs->token.text);
        for (unsigned i = 0; field && i < c->function->decl->arity; i++) {
            if (lhs->symbol == c->function->params[i]) {
                require_access(c->source, field->private_field, lhs->token);
                lhs->symbol = field;
                lhs->type = type = field->type;
            }
        }
    }
    Symbol *target = lhs->symbol;
    if (lhs->kind == EX_INDEX) {
        target = lhs->left->symbol;
    }
    if (!target && !(lhs->kind == EX_MEMBER && type == &unknown)) {
        error_at(c->source, lhs->token.at, "expected an assignable definition");
    }
    if (target && target->is_const) {
        error_at(c->source, lhs->token.at, "cannot assign to const '%s'", target->name);
    }
    if (expr->right && !compatible(check_expr(c, expr->right), type) &&
        !(!c->source->compilation->narrow && type == &type_double && expr->right->type == &type_num)) {
        if (type->callable && expr->right->type->callable) {
            error_at(c->source, expr->token.at, "cannot assign a different callable to '%s'", lhs->token.text);
        }
        error_at(c->source, expr->token.at, "cannot assign %s to %s", expr->right->type->name, type->name);
    }
    if (type == &type_str && expr->token.kind == TK_ADD_SET) {
        c->program->runtime = true;
        return type;
    }
    if (type != &unknown && expr->token.kind != '=' && (!numeric(type) ||
            (expr->token.kind == TK_MOD_SET && type != &type_num))) {
        error_at(c->source, expr->token.at, "invalid update for %s", type->name);
    }
    return type;
}

static Type *check_binary(Checker *c, Expr *expr) {
    Type *left = check_expr(c, expr->left);
    int op = expr->token.kind;
    Checker rhs = *c;
    if (op == TK_AND || op == TK_OR) {
        rhs.lazy |= expr->left->kind != EX_LITERAL || (expr->left->integer != 0) == (op == TK_OR);
    }
    Type *right = check_expr(&rhs, expr->right);
    if (c->infer_base && (left == &unknown || right == &unknown)) return &unknown;
    Type *known = left == &unknown ? right : left;
    if (known == &unknown) {
        switch (op) {
            case '+': case '-': case '*': case '/': case '%': return &unknown;
            default: return &type_bool;
        }
    }
    if (!c->source->compilation->narrow && left != right && numeric(left) && numeric(right)) {
        if (op == '+' || op == '-' || op == '*' || op == '/') return &type_double;
        if (op == TK_EQ || op == TK_NE || op == '<' || op == '>' || op == TK_LE || op == TK_GE) {
            return &type_bool;
        }
    }
    if (compatible(left, right)) {
        if (op == '+' && known == &type_str) {
            c->program->runtime = true;
            return &type_str;
        }
        if (op == TK_AND || op == TK_OR) {
            if (known == &type_bool) {
                return known;
            }
        } else if (op == TK_EQ || op == TK_NE) {
            if (scalar(known)) {
                return &type_bool;
            }
        } else if ((op == '<' || op == '>' || op == TK_LE || op == TK_GE) &&
                   (numeric(known) || known == &type_byte || known == &type_char)) {
            return &type_bool;
        } else if (numeric(known) && (op != '%' || known == &type_num)) {
            return known;
        }
    }
    error_at(c->source, expr->token.at, "operator '%s' cannot combine %s and %s",
             expr->token.text, left->name, right->name);
}

static Type *check_array(Checker *c, Expr *expr) {
    if (!expr->count) {
        error_at(c->source, expr->token.at, "cannot infer the element type of an empty array");
    }
    Type *element = &unknown;
    for (Expr *item = expr->right; item; item = item->next) {
        Type *type = check_expr(c, item);
        if (!c->source->compilation->narrow && numeric(element) && numeric(type) && type != element) {
            element = &type_double;
            continue;
        }
        if (!scalar(type) || !compatible(type, element)) {
            error_at(c->source, item->token.at, "array elements must have one scalar type");
        }
        if (element == &unknown) element = type;
    }
    if (element == &unknown) return &unknown;
    for (Type *type = c->program->arrays; type; type = type->next) {
        if (type->element == element && type->length == expr->count) return type;
    }
    Type *array = allocate(c->source, sizeof(*array));
    size_t size = strlen(element->name) + 16;
    char *name = allocate(c->source, size);
    snprintf(name, size, "%s[%u]", element->name, expr->count);
    array->name = name;
    array->element = element;
    array->length = expr->count;
    array->next = c->program->arrays;
    c->program->arrays = array;
    return array;
}

static Type *literal_type(int kind) {
    switch (kind) {
        case TK_NAME: return &type_null;
        case TK_INT: return &type_num;
        case TK_FLOAT: return &type_double;
        case TK_STRING: return &type_str;
        default: return &type_bool;
    }
}

static Type *infer(Checker *c, Expr *expr) {
    Token token = expr->token;
    switch (expr->kind) {
        case EX_LAMBDA:
            return check_lambda(c, expr->lambda);
        case EX_ARRAY:
            return check_array(c, expr);
        case EX_INDEX: {
            Type *array = check_expr(c, expr->left);
            if (!compatible(check_expr(c, expr->right), &type_num)) {
                error_at(c->source, token.at, "array index must be num");
            }
            if (array == &unknown) return &unknown;
            if (!array->element) error_at(c->source, token.at, "indexing requires an array");
            return array->element;
        }
        case EX_LITERAL:
            return literal_type(token.kind);
        case EX_NAME: {
            expr->symbol = resolve(c, token.text);
            if (expr->symbol) {
                Symbol *origin = expr->symbol;
                while (origin->capture_from) origin = origin->capture_from;
                require_access(c->source, origin->private_field, token);
                return expr->symbol->type;
            }
            Stmt *fn = module_declaration(c->module, token.text);
            if (!fn && same(token.text, "null")) {
                expr->kind = EX_LITERAL;
                return &type_null;
            }
            if (fn && fn->kind == ST_FUNCTION && !same(token.text, "main")) {
                if (is_object(fn, true)) {
                    error_at(c->source, token.at, "object type '%s' requires construction", token.text);
                }
                return function_value(c, fn);
            }
            error_at(c->source, token.at, "unknown definition '%s'", token.text);
        }
        case EX_MEMBER: {
            Type *owner = check_expr(c, expr->left);
            if (owner == &unknown) return &unknown;
            if (owner == &type_std) {
                Type *ns = library_namespace(join(c->source, "std.", token.text));
                if (ns) return ns;
            }
            /* Lower postfix .await only on futures, preserving ordinary member names. */
            if (owner->handle && strchr("NSB", owner->handle) && same(token.text, "await")) {
                Expr *member = allocate(c->source, sizeof(*member));
                *member = *expr;
                member->next = NULL;
                expr->kind = EX_CALL;
                expr->left = member;
                return check_library(c, owner, expr);
            }
            if (library_constant(owner, expr)) return &type_double;
            if (owner->module) {
                Stmt *fn = module_declaration(owner->module, token.text);
                require_access(c->source, fn, token);
                expr->symbol = lookup(owner->module->globals, token.text);
                if (!expr->symbol) {
                    if (fn && fn->kind == ST_FUNCTION && !fn->object) return function_value(c, fn);
                    error_at(c->source, token.at, "module '%s' has no value '%s'", owner->name, token.text);
                }
                return expr->symbol->type;
            }
            expr->symbol = lookup(owner->fields, token.text);
            if (expr->symbol) require_access(c->source, expr->symbol->private_field, token);
            if (!expr->symbol) {
                return method_value(c, expr, owner, false);
            }
            return expr->symbol->type;
        }
        case EX_STATIC:
            return method_value(c, expr, type_path(c, expr->left), true);
        case EX_CALL:
            return check_call(c, expr);
        case EX_POSTFIX:
        case EX_ASSIGN:
            return check_update(c, expr);
        case EX_UNARY: {
            Type *operand = check_expr(c, expr->left);
            if (operand == &unknown) return &unknown;
            if (token.kind == '!' ? operand != &type_bool : !numeric(operand)) {
                error_at(c->source, token.at, "invalid '%s' operand of type %s", token.text, operand->name);
            }
            return operand;
        }
        case EX_BINARY:
            return check_binary(c, expr);
        case EX_CONDITIONAL: {
            if (!compatible(check_expr(c, expr->left), &type_bool)) {
                error_at(c->source, token.at, "conditional requires a bool condition");
            }
            Checker arm = *c;
            bool known = expr->left->kind == EX_LITERAL;
            /* Check a simple base value before a possible recursive call.
               This changes only type discovery, never branch evaluation. */
            bool reverse = c->tail == expr && expr->right->kind == EX_CALL &&
                           (expr->alternative->kind == EX_LAMBDA || expr->alternative->kind == EX_NAME);
            Expr *first = reverse ? expr->alternative : expr->right;
            Expr *second = reverse ? expr->right : expr->alternative;
            bool choose_first = (expr->left->integer != 0) != reverse;
            arm.lazy = c->lazy || !known || !choose_first;
            if (c->tail == expr) arm.tail = first;
            Type *a = check_expr(&arm, first);
            /* A lambda's environment type belongs to this specialization.
               Rechecking its syntax in a return probe would create a different
               callable, even when both arms return this exact closure. */
            if (c->tail == expr && !c->deferred && a->callable && !c->function->result &&
                (!c->function->owner || c->function->owner->init != c->function->decl)) {
                c->function->result = a;
            }
            arm.lazy = c->lazy || !known || choose_first;
            if (c->tail == expr) arm.tail = second;
            Type *b = check_expr(&arm, second);
            if (!c->source->compilation->narrow && numeric(a) && numeric(b) && a != b) {
                return &type_double;
            }
            if (!compatible(a, b)) {
                error_at(c->source, token.at, "conditional branches must have the same type");
            }
            Type *result = a == &unknown ? b : a;
            if (result == &type_void || is_module(result)) {
                error_at(c->source, token.at, "conditional branches must produce a value");
            }
            return result;
        }
    }
    error_at(c->source, token.at, "invalid expression");
}

static void check_static_bounds(Checker *c, Expr *expr) {
    Expr *rhs = expr->right;
    if (!rhs || !rhs->known_integer) return;
    int64_t n = rhs->integer;
    int op = expr->token.kind;
    if (expr->kind == EX_INDEX && expr->left->type->element &&
        (n < 0 || (uint64_t)n >= expr->left->type->length)) {
        error_at(c->source, rhs->token.at, "array index out of bounds: %lld for length %u",
                 (long long)n, expr->left->type->length);
    }
    if (expr->builtin == BUILTIN_CAST) {
        if (expr->type == &type_byte && (n < 0 || n > 255)) {
            error_at(c->source, rhs->token.at, "byte out of range (expected 0..255)");
        }
        if (expr->type == &type_char &&
            (n < 0 || n > 0x10ffff || (n >= 0xd800 && n <= 0xdfff))) {
            error_at(c->source, rhs->token.at, "invalid Unicode scalar");
        }
    }
    if (expr->type == &type_num &&
        ((expr->kind == EX_BINARY && (op == '/' || op == '%')) ||
         (expr->kind == EX_ASSIGN && (op == TK_DIV_SET || op == TK_MOD_SET)))) {
        if (!n) error_at(c->source, rhs->token.at, "integer division by zero");
        int64_t min = c->source->compilation->wide ? INT64_MIN : INT32_MIN;
        if (n == -1 && expr->left->known_integer && expr->left->integer == min) {
            error_at(c->source, expr->token.at, "integer division overflow");
        }
    }
}

/* Parser depth and specialization depth are bounded separately, but they
   can multiply. Count the active semantic walk across function boundaries. */
static void enter_check(Checker *c, Token token) {
    if (++c->program->check_depth > 2048) {
        error_at(c->source, token.at, "semantic analysis too deeply nested");
    }
}

static Type *check_expr(Checker *c, Expr *expr) {
    enter_check(c, expr->token);
    expr->type = infer(c, expr);
    c->program->check_depth--;
    if (expr->symbol && expr->symbol->constant) {
        Expr *value = expr->symbol->constant;
        expr->kind = EX_LITERAL;
        expr->token.kind = value->token.kind;
        expr->token.text = value->token.text;
        expr->real = value->real;
        expr->integer = value->integer;
    }
    if (expr->type == &type_num) {
        Compilation *compilation = c->source->compilation;
        infer_integer(expr, !compilation->narrow);
        if (expr->builtin == BUILTIN_CAST && expr->right->type == &type_double) {
            Expr *arg = expr->right;
            bool negative = false;
            while (arg->kind == EX_UNARY) {
                if (arg->token.kind == '-') negative = !negative;
                arg = arg->left;
            }
            if (arg->kind == EX_LITERAL) {
                double value = negative ? -arg->real : arg->real;
                double limit = compilation->narrow ? 0x1p31 : 0x1p63;
                if (value >= -limit && value < limit) {
                    expr->integer = (int64_t)value;
                    expr->known_integer = true;
                } else if (!c->lazy) {
                    error_at(c->source, arg->token.at, "numeric conversion out of range");
                }
            }
        }
        if (compilation->automatic && !compilation->wide && expr->known_integer &&
            (expr->integer < INT32_MIN || expr->integer > INT32_MAX)) {
            longjmp(compilation->on_error, FRONTEND_WIDEN);
        }
    }
    if (!c->lazy) check_static_bounds(c, expr);
    return expr->type;
}

static void check_macro(Checker *c, Stmt *stmt) {
    Checker macro = *c;
    macro.lazy = true; /* Constant evaluation selects the live arms itself. */
    Type *type = check_expr(&macro, stmt->expr);
    Expr *value = fold_constant(c->source, stmt->expr);
    if (type == &type_null) value->token.kind = TK_NAME;
    stmt->symbol = bind(c, stmt->token, type, true);
    stmt->symbol->constant = value;
}

static void check_var(Checker *c, Stmt *stmt) {
    Type *type = check_expr(c, stmt->expr);
    if (type == &type_void) {
        error_at(c->source, stmt->token.at, "initializer must produce a value");
    }
    stmt->symbol = bind(c, stmt->token, type, stmt->is_const);
    if (stmt->is_const && stmt->expr->known_integer && (c->function || c->scope == c->globals)) {
        stmt->symbol->integer_initializer = stmt->expr;
    }
}

static bool check_return(Checker *c, Stmt *stmt) {
    Function *fn = c->function;
    c->tail = stmt->expr;
    Type *type = stmt->expr ? check_expr(c, stmt->expr) : &type_void;
    c->tail = NULL;
    if (fn->owner && fn->owner->init == fn->decl) {
        if (stmt->kind == ST_YIELD) {
            type = &type_void;
        } else if (type != &type_void) {
            error_at(c->source, stmt->token.at, "init cannot return a value");
        }
    }
    if (stmt->kind == ST_RETURN && stmt->expr && type == &type_void) {
        error_at(c->source, stmt->token.at, "return expression must produce a value");
    }
    if (is_module(type) || (fn->result && !compatible(type, fn->result))) {
        error_at(c->source, stmt->token.at, "inconsistent or invalid return type %s", type->name);
    }
    if (!c->infer_base || type != &unknown || !fn->result) fn->result = type;
    return true;
}

static bool check_sequence(Checker *c, Stmt *head) {
    bool returned = false;
    for (Stmt *s = head; s; s = s->next) {
        if (check_stmt(c, s)) {
            returned = true;
        }
    }
    return returned;
}

static bool scoped(Checker *c, Stmt *stmt) {
    Scope scope = {.parent = c->scope};
    Checker child = *c;
    child.scope = &scope;
    return check_stmt(&child, stmt);
}

static bool check_switch(Checker *c, Stmt *stmt) {
    if (!compatible(check_expr(c, stmt->expr), &type_num)) {
        error_at(c->source, stmt->token.at, "switch expects num");
    }
    bool has_default = false, exits = false, last_returns = false;
    Checker sw = *c;
    sw.switch_break = &exits;
    for (Stmt *branch = stmt->body; branch; branch = branch->next) {
        Expr *label = branch->expr;
        if (!label) {
            if (has_default) error_at(c->source, branch->token.at, "duplicate default");
            has_default = true;
        } else {
            if (label->kind == EX_NAME || label->kind == EX_MEMBER || label->kind == EX_UNARY) {
                check_expr(c, label);
            }
            if (label->kind == EX_UNARY && label->token.kind == '-' &&
                label->left->kind == EX_LITERAL && label->left->token.kind == TK_INT) {
                label->integer = fold_constant(c->source, label)->integer;
            } else if (label->kind != EX_LITERAL || label->token.kind != TK_INT) {
                error_at(c->source, label->token.at, "case expects an integer literal");
            }
            for (Stmt *prev = stmt->body; prev != branch; prev = prev->next) {
                if (prev->expr && prev->expr->integer == label->integer) {
                    error_at(c->source, label->token.at, "duplicate case value");
                }
            }
        }
        last_returns = scoped(&sw, branch);
    }
    return has_default && last_returns && !exits;
}

static bool check_stmt_inner(Checker *c, Stmt *stmt) {
    if (stmt->visibility != VIS_DEFAULT) {
        error_at(c->source, stmt->token.at, "visibility requires a root declaration or object member");
    }
    switch (stmt->kind) {
        case ST_SWITCH:
            return check_switch(c, stmt);
        case ST_CASE:
            return check_sequence(c, stmt->body);
        case ST_BLOCK: {
            Scope scope = {.parent = c->scope};
            Checker block = *c;
            block.scope = &scope;
            return check_sequence(&block, stmt->body);
        }
        case ST_VAR:
            check_var(c, stmt);
            break;
        case ST_DEFINE:
            check_macro(c, stmt);
            break;
        case ST_FUNCTION: {
            if (stmt->is_interface) error_at(c->source, stmt->token.at, "interface requires module scope");
            if (stmt->base) error_at(c->source, stmt->token.at, "extends requires an object declaration");
            if (!stmt->body) error_at(c->source, stmt->token.at, "bodyless declarations require an object");
            if (stmt->is_annotation) error_at(c->source, stmt->token.at, "register annotations at module scope or on static methods");
            if (stmt->is_static) error_at(c->source, stmt->token.at, "static is only valid on methods");
            Expr *value = allocate(c->source, sizeof(*value));
            value->kind = EX_LAMBDA;
            value->token = stmt->token;
            value->type = check_lambda(c, stmt);
            stmt->expr = value;
            stmt->kind = ST_VAR;
            stmt->symbol = bind(c, stmt->token, value->type, true);
            break;
        }
        case ST_IMPLEMENT:
            error_at(c->source, stmt->token.at, "implement requires module scope");
        case ST_EXPR:
            check_expr(c, stmt->expr);
            break;
        case ST_RETURN:
        case ST_YIELD:
            return check_return(c, stmt);
        case ST_EVAL:
            if (!scalar(check_expr(c, stmt->expr))) {
                error_at(c->source, stmt->token.at, "eval expects a scalar expression");
            }
            break;
        case ST_IF: {
            if (!compatible(check_expr(c, stmt->expr), &type_bool)) {
                error_at(c->source, stmt->expr->token.at, "if requires a bool condition");
            }
            bool then_returns = scoped(c, stmt->body);
            bool else_returns = stmt->other && scoped(c, stmt->other);
            return then_returns && else_returns;
        }
        case ST_LOOP:
        case ST_DO:
        case ST_RANGE:
        case ST_REPEAT: {
            Scope scope = {.parent = c->scope};
            Checker loop = *c;
            loop.scope = &scope;
            loop.switch_break = NULL;
            loop.loops++;
            if (stmt->kind == ST_RANGE) {
                Type *first = check_expr(c, stmt->expr);
                Type *item = &type_num;
                if (stmt->step) {
                    if (!compatible(first, &type_num)) {
                        error_at(c->source, stmt->expr->token.at, "range start must be num");
                    }
                    if (!compatible(check_expr(c, stmt->step), &type_num)) {
                        error_at(c->source, stmt->step->token.at, "range end must be num");
                    }
                } else {
                    item = iterable_item(first);
                    if (!item && first != &unknown) {
                        error_at(c->source, stmt->expr->token.at, "range loop requires an array or collection");
                    }
                    if (!item) item = &unknown;
                    if (first->handle) c->program->runtime = true;
                }
                stmt->init->symbol = bind(&loop, stmt->init->token, item, stmt->init->is_const);
                scoped(&loop, stmt->body);
                break;
            }
            if (stmt->init) {
                check_stmt(&loop, stmt->init);
            }
            Type *expected = stmt->kind == ST_REPEAT ? &type_num : &type_bool;
            if (stmt->expr && !compatible(check_expr(&loop, stmt->expr), expected)) {
                error_at(c->source, stmt->expr->token.at, "loop expects %s", expected->name);
            }
            if (stmt->kind == ST_REPEAT && stmt->expr->known_integer && stmt->expr->integer < 0) {
                error_at(c->source, stmt->expr->token.at, "negative repeat count");
            }
            if (stmt->step) {
                check_expr(&loop, stmt->step);
            }
            scoped(&loop, stmt->body);
            break;
        }
        case ST_BREAK:
        case ST_CONTINUE:
            if (stmt->kind == ST_BREAK && c->switch_break) {
                *c->switch_break = true;
            } else if (!c->loops) {
                error_at(c->source, stmt->token.at, "'%s' outside loop", stmt->token.text);
            }
            break;
    }
    return false;
}

static bool check_stmt(Checker *c, Stmt *stmt) {
    enter_check(c, stmt->token);
    bool returns = check_stmt_inner(c, stmt);
    c->program->check_depth--;
    return returns;
}

typedef enum { SPECIALIZE, DISCOVER_CAPTURES, INFER_BASE } CheckMode;

static Function *check_function(Checker *c, Stmt *fn, Type *owner, Expr *args, CheckMode mode);

static Function *matching_function(Stmt *fn, Expr *args) {
    for (Function *f = fn->specializations; f; f = f->same_decl) {
        unsigned i = 0;
        Expr *arg = args;
        while (arg && f->params[i]->type == arg->type) {
            i++;
            arg = arg->next;
        }
        if (!arg) return f;
    }
    return NULL;
}

/* Revisit an active specialization with its concrete parameter types. This
   preserves lexical scopes and joins both conditional branches. Only follow
   known specializations, once per active function, even for mutual recursion. */
static Type *probe_result(Checker *c, Function *fn, Expr *args) {
    if (fn->result) return fn->result;
    if (fn->probed) return &unknown;
    fn->probed = true;
    Function *base = check_function(c, fn->decl, fn->owner, args, INFER_BASE);
    if (base->result != &unknown) fn->result = base->result;
    return base->result;
}

static Type *deferred_result(Checker *c, Stmt *fn, Expr *args) {
    if (!c->infer_base) return &unknown;
    Function *known = matching_function(fn, args);
    return known ? probe_result(c, known, args) : &unknown;
}

static Function *check_function(Checker *c, Stmt *fn, Type *owner, Expr *args, CheckMode mode) {
    Program *program = c->program;
    Stmt *definition = fn->implementation ? fn->implementation : fn;
    Module *module = definition->module;
    Source *source = module->source;
    if (!definition->body) {
        error_at(source, definition->token.at, "bodyless declarations require an object");
    }
    Function *known = mode == SPECIALIZE ? matching_function(fn, args) : NULL;
    if (known) {
        if (known->checking && (known != c->function || !(fn->attributes & ATTR_TAILREC))) {
            program->guard_recursion = true;
            known->check_stack = true;
        }
        if (!known->result && probe_result(c, known, args) == &unknown) {
            error_at(source, definition->token.at, "cannot infer recursive return type of '%s', provide a base return",
                     fn->token.text);
        }
        return known;
    }
    if (c->call_depth >= 128) {
        error_at(source, definition->token.at, "function inference too deeply nested");
    }
    Function *f = allocate(c->source, sizeof(*f));
    f->decl = fn;
    f->owner = owner;
    /* main cannot be called, so it never needs a pristine recursive probe. */
    bool entry = !owner && !fn->is_lambda && same(fn->token.text, "main");
    f->body = entry ? definition->body : clone_body(source, definition->body);
    f->params = allocate(c->source, sizeof(Symbol *) * fn->arity);
    bool deferred = mode != SPECIALIZE || (fn->arity && !args);
    if (!deferred) {
        f->index = program->function_count++;
        f->same_decl = fn->specializations;
        fn->specializations = f;
        f->next = program->functions;
        program->functions = f;
    }

    /* A separate implementation sees its own imports and the declared object's fields. */
    Scope globals = {.names = module->globals};
    Scope fields = {.parent = &globals};
    if (owner && !fn->is_static) {
        fields.names = owner->fields;
    }
    Scope params = {.parent = fn->is_lambda ? NULL : &fields};
    Checker inner = {.source = source, .program = program, .module = module, .globals = &globals,
                     .scope = &params, .function = f, .call_depth = c->call_depth + 1,
                     .deferred = deferred, .validation_only = c->validation_only || mode != SPECIALIZE,
                     .infer_base = mode == INFER_BASE, .enclosing = mode == DISCOVER_CAPTURES ? c : NULL};
    unsigned index = 0;
    for (Param *p = definition->params; p; p = p->next) {
        f->params[index++] = bind(&inner, p->name, args ? args->type : &unknown, false);
        if (args) args = args->next;
    }
    f->checking = true;
    bool returns = f->body->kind == ST_BLOCK ? check_sequence(&inner, f->body->body)
                                             : check_stmt(&inner, f->body);
    f->checking = false;
    if ((fn->attributes & ATTR_TAILREC) && !f->tail_call) {
        error_at(source, definition->token.at, "@tailrec requires a direct recursive return");
    }
    if (!f->result) {
        f->result = &type_void;
    }
    if (entry) {
        if (f->result != &type_void && f->result != &type_num) {
            error_at(source, definition->token.at, "program result must be an integer");
        }
    } else if (f->result != &type_void && !returns) {
        error_at(source, definition->token.at, "not all paths return a value in '%s'", fn->token.text);
    }
    return f;
}

static Function *specialize(Checker *c, Stmt *fn, Type *owner, Expr *args) {
    return check_function(c, fn, owner, args, SPECIALIZE);
}

/* Each instantiation of the enclosing function can give the same lambda a
   different environment type. Never attach that type to the parser template. */
static Type *check_lambda(Checker *c, Stmt *template) {
    Stmt *fn = allocate(c->source, sizeof(*fn));
    *fn = *template;
    fn->next = NULL;
    fn->module = c->module;
    fn->is_lambda = true;
    fn->specializations = NULL;
    Type *type = function_value(c, fn);
    for (Param *ref = fn->references; ref; ref = ref->next) {
        Token token = ref->name;
        Symbol *source = resolve(c, token.text);
        if (!source || source->is_field || source->is_const || source->is_self) {
            error_at(c->source, token.at, "reference capture requires a mutable binding: '%s'", token.text);
        }
        for (Param *p = fn->params; p; p = p->next) {
            if (same(p->name.text, token.text)) {
                error_at(c->source, token.at, "reference capture conflicts with parameter '%s'", token.text);
            }
        }
        if (lookup(type->captures, token.text)) {
            error_at(c->source, token.at, "duplicate reference capture '%s'", token.text);
        }
        Symbol *capture = allocate(c->source, sizeof(*capture));
        capture->name = source->name;
        capture->type = source->type;
        capture->capture_from = source;
        capture->index = type->field_count++;
        capture->by_reference = true;
        capture->next = type->captures;
        type->captures = capture;
        source->boxed = true;
        c->program->runtime = true;
    }
    /* Intermediate lambdas in this probe may still contain unresolved types. */
    Program temporary = *c->program;
    Checker discovery = *c;
    discovery.program = &temporary;
    check_function(&discovery, fn, NULL, NULL, DISCOVER_CAPTURES);
    return type;
}

/* An executable statement makes named children local functions. Only root
   declarations retain the original fields-only object shorthand. */
static bool is_object(Stmt *decl, bool root) {
    if (!decl->body || decl->body->kind != ST_BLOCK || (root && same(decl->token.text, "main"))) {
        return false;
    }
    if (decl->is_interface || decl->base) return true;
    bool has_methods = false;
    for (Stmt *s = decl->body->body; s; s = s->next) {
        if (s->kind == ST_FUNCTION) {
            has_methods = true;
        } else if (s->kind != ST_VAR) {
            return false;
        }
    }
    return has_methods || (root && decl->arity == 0 && decl->body->body);
}

bool contains_base(Type *tree, Type *base) {
    if (!tree) return false;
    if (tree == base || contains_base(tree->base, base)) return true;
    for (Parent *p = tree->additional; p; p = p->next) {
        if (contains_base(p->type, base)) return true;
    }
    return false;
}

static void check_disjoint(Checker *c, Type *derived, Type *other, Token use) {
    if (!other) return;
    if (contains_base(derived, other)) {
        error_at(c->source, use.at, "repeated base object '%s'", other->name);
    }
    for (Stmt *s = other->decl->body->body; s; s = s->next) {
        if (!same(s->token.text, "init") && inherited_member(derived, s->token.text)) {
            error_at(c->source, use.at, "ambiguous inherited member '%s'", s->token.text);
        }
    }
    check_disjoint(c, derived, other->base, use);
    for (Parent *p = other->additional; p; p = p->next) {
        check_disjoint(c, derived, p->type, use);
    }
}

/* The primary parent stays at offset zero. Additional parents occupy their
   own subobjects. Field aliases share the original declaring type and slot. */
static void inherit(Checker *c, Type *derived, Expr *bases, Scope *fields) {
    Parent **tail = &derived->additional;
    for (Expr *path = bases; path; path = path->next) {
        Type *base = type_path(c, path);
        if (!base || !base->decl || !base->complete || base->decl->is_interface) {
            error_at(c->source, path->token.at, "extends requires a previously defined object");
        }
        if (base->depth >= 128) error_at(c->source, path->token.at, "inheritance too deeply nested");
        if (derived->depth <= base->depth) derived->depth = base->depth + 1;
        if (path == bases) {
            derived->base = base;
            derived->field_count = base->field_count;
            fields->names = base->fields;
            continue;
        }
        check_disjoint(c, derived, base, path->token);
        Stmt *first = constructor(derived);
        Stmt *next = constructor(base);
        if (first && next && first->arity && next->arity && first->arity != next->arity) {
            error_at(c->source, path->token.at, "incompatible base constructor arities");
        }
        Parent *parent = allocate(c->source, sizeof(*parent));
        parent->type = base;
        parent->index = derived->field_count++;
        *tail = parent;
        tail = &parent->next;
        for (Symbol *field = base->fields; field; field = field->next) {
            Symbol *alias = allocate(c->source, sizeof(*alias));
            *alias = *field;
            alias->next = fields->names;
            fields->names = alias;
        }
    }
}

static void check_object(Checker *c, Stmt *decl, Type *parent) {
    if (decl->is_annotation || decl->optimization || decl->attributes) {
        error_at(c->source, decl->token.at, "function annotations cannot decorate an object");
    }
    if (decl->arity) {
        error_at(c->source, decl->token.at, "declare constructor parameters on init");
    }
    Type *type = allocate(c->source, sizeof(*type));
    Scope fields = {.parent = c->globals};
    inherit(c, type, decl->base, &fields);
    decl->object = type;
    type->decl = decl;
    const char *prefix = parent ? parent->name :
        (decl->module->source == c->program->source ? NULL : decl->module->name);
    type->name = prefix ? join(c->source, join(c->source, prefix, "."), decl->token.text)
                        : decl->token.text;
    type->index = c->program->object_count++;
    type->next = c->program->objects;
    c->program->objects = type;
    for (Stmt *member = decl->body->body; member; member = member->next) {
        member->module = decl->module;
    }
    Checker field_checker = *c;
    field_checker.scope = &fields;
    for (Stmt *s = decl->body->body; s; s = s->next) {
        if (decl->is_interface && (s->kind != ST_FUNCTION || s->body || s->is_static ||
            s->visibility == VIS_PRIVATE || same(s->token.text, "init"))) {
            error_at(c->source, s->token.at, "interface requires public instance method signatures");
        }
        if (s->is_annotation && !s->is_static) {
            error_at(c->source, s->token.at, "annotation methods must be static");
        }
        if (s->kind != ST_FUNCTION && s->kind != ST_VAR) {
            error_at(c->source, s->token.at, "expected a field or method");
        }
        if (find_decl(decl->body->body, s->token.text) != s) {
            error_at(c->source, s->token.at, "duplicate member '%s'", s->token.text);
        }
        Stmt *inherited = inherited_member(type, s->token.text);
        require_access(c->source, inherited, s->token);
        if (inherited && (inherited->kind != ST_FUNCTION || inherited->object ||
                          s->kind != ST_FUNCTION || is_object(s, false))) {
            error_at(c->source, s->token.at, "cannot hide inherited member '%s'", s->token.text);
        }
        if (inherited && !same(s->token.text, "init") &&
            (s->arity != inherited->arity || s->is_static != inherited->is_static)) {
            error_at(c->source, s->token.at, "override of '%s' must preserve arity and static status", s->token.text);
        }
        if (s->kind == ST_VAR) {
            check_var(&field_checker, s);
            if (is_module(s->symbol->type) || s->symbol->type->decl == decl) {
                error_at(c->source, s->token.at, "invalid field type '%s'", s->symbol->type->name);
            }
            s->symbol->field_owner = type;
            s->symbol->is_field = true;
            if (s->visibility == VIS_PRIVATE) s->symbol->private_field = s;
            s->symbol->index = type->field_count++;
        } else if (same(s->token.text, "init")) {
            if (s->base) error_at(c->source, s->token.at, "init cannot extend an object");
            if (s->is_static) {
                error_at(c->source, s->token.at, "init cannot be static");
            }
            Stmt *parent_init = constructor(type);
            if (parent_init && parent_init->arity && parent_init->arity != s->arity) {
                error_at(c->source, s->token.at, "base constructor expects %u arguments", parent_init->arity);
            }
            type->init = s;
        } else if (is_object(s, false)) {
            if (s->is_static) error_at(c->source, s->token.at, "nested object cannot be static");
            check_object(c, s, type);
            /* A constructor-free nested object also lives inside every parent instance. */
            if (!s->is_interface && !constructor(s->object)) {
                s->symbol = bind(&field_checker, s->token, s->object, false);
                s->symbol->field_owner = type;
                s->symbol->is_field = true;
                if (s->visibility == VIS_PRIVATE) s->symbol->private_field = s;
                s->symbol->index = type->field_count++;
            }
        }
    }
    type->fields = fields.names;
    type->complete = true;
}

static void bind_implementation(Stmt *impl, Module *target) {
    Source *source = impl->module->source;
    ImplementationPath *path = impl->path;
    Stmt *object = NULL;
    for (Param *part = path->objects; part; part = part->next) {
        object = object ? find_decl(object->body->body, part->name.text)
                        : module_declaration(target, part->name.text);
        require_access(source, object, part->name);
        if (!object || !object->object) {
            error_at(source, part->name.at, "unknown object '%s' in module '%s'",
                     part->name.text, target->name);
        }
    }
    if (object->is_interface) {
        error_at(source, impl->token.at, "cannot implement an interface member directly");
    }
    Stmt *member = find_decl(object->body->body, impl->token.text);
    require_access(source, member, impl->token);
    if (!member || member->kind != ST_FUNCTION) {
        error_at(source, impl->token.at, "no method declaration for '%s.%s'",
                 object->token.text, impl->token.text);
    }
    if (member->body || member->implementation) {
        Stmt *first = member->implementation ? member->implementation : member;
        error_at(source, impl->token.at, "duplicate implementation of '%s.%s' (already defined in %s)",
                 object->token.text, impl->token.text, first->module->source->path);
    }
    if (member->is_static != impl->is_static) {
        error_at(source, impl->token.at, "use '%s' to implement '%s'",
                 member->is_static ? "::" : ".", member->token.text);
    }
    if (member->arity != impl->arity) {
        error_at(source, impl->token.at, "implementation of '%s' expects %u parameters, got %u",
                 member->token.text, member->arity, impl->arity);
    }
    member->implementation = impl;
}

static Stmt *declare_module(Program *program, Module *module) {
    Source *source = module->source;
    Scope globals = {0};
    Checker c = {.source = source, .program = program, .module = module,
                 .globals = &globals, .scope = &globals};
    module->type = allocate(source, sizeof(Type));
    module->type->name = module->name;
    module->type->module = module;
    Stmt *entry = NULL;
    for (Stmt *decl = module->roots; decl; decl = decl->next) {
        module->globals = globals.names;
        if (decl->kind == ST_IMPLEMENT) continue;
        Token name = decl->token;
        if (module_declaration(module, name.text) != decl) {
            error_at(source, name.at, "duplicate root definition '%s'", name.text);
        }
        if (decl->is_static) {
            error_at(source, name.at, "static is only valid on methods");
        }
        if (decl->kind == ST_FUNCTION && !decl->body) {
            error_at(source, name.at, "bodyless declarations require an object");
        }
        if (same(name.text, "main")) {
            if (source != program->source) {
                error_at(source, name.at, "imported modules cannot declare main");
            }
            if (decl->kind != ST_FUNCTION || decl->arity || decl->base) {
                error_at(source, name.at, "expected 'var main() =>' with no parameters");
            }
            entry = decl;
        } else if (decl->kind == ST_DEFINE) {
            check_macro(&c, decl);
        } else if (decl->kind == ST_VAR) {
            check_var(&c, decl);
            if (source->compilation->shared && !is_module(decl->symbol->type)) {
                if (!decl->is_const) {
                    error_at(source, name.at, "shared libraries require constant globals");
                }
                decl->symbol->constant = fold_constant(source, decl->expr);
            }
            /* An initializer after the import can already call these methods. */
            Module *target = decl->symbol->type->module;
            if (target) {
                for (Stmt *s = module->roots; s; s = s->next) {
                    if (s->kind == ST_IMPLEMENT && same(s->path->alias.text, name.text)) {
                        bind_implementation(s, target);
                    }
                }
            }
        } else if (is_object(decl, true)) {
            check_object(&c, decl, NULL);
        }
    }
    module->globals = globals.names;
    /* An implementation may precede its import. Diagnose unresolved aliases last. */
    for (Stmt *s = module->roots; s; s = s->next) {
        if (s->kind != ST_IMPLEMENT) continue;
        Token name = s->path->alias;
        Symbol *alias = lookup(module->globals, name.text);
        if (!alias || !alias->type->module) {
            error_at(source, name.at, "expected an imported project module, found '%s'", name.text);
        }
    }
    return entry;
}

static void validate_object(Checker *c, Stmt *decl) {
    for (Stmt *member = decl->body->body; member; member = member->next) {
        if (member->object) {
            validate_object(c, member);
        } else if (member->kind == ST_FUNCTION && (member->body || member->implementation)) {
            specialize(c, member, decl->object, NULL);
        }
    }
}

static void validate_bodies(Checker *c, Module *module) {
    for (Stmt *s = module->roots; s; s = s->next) {
        if (s->object) {
            validate_object(c, s);
        } else if (s->kind == ST_FUNCTION) {
            specialize(c, s, NULL, NULL);
        }
    }
}

/* A shared library has no Bid caller to infer parameter types from. Give
   each public entry point one concrete num specialization. Calls inside
   the library can still instantiate private variants at other types. */
static void specialize_exports(Checker *c) {
    Program *program = c->program;
    bool found = false;
    for (Module *m = program->modules; m; m = m->next) {
        if (m->source != c->source) continue;
        for (Stmt *s = m->roots; s; s = s->next) {
            if (s->kind != ST_FUNCTION || s->object || s->visibility != VIS_EXPORT) continue;
            Expr *args = NULL;
            for (unsigned i = 0; i < s->arity; i++) {
                Expr *arg = allocate(c->source, sizeof(*arg));
                arg->type = &type_num;
                arg->next = args;
                args = arg;
            }
            Function *fn = specialize(c, s, NULL, args);
            if (fn->result != &type_num && fn->result != &type_double && fn->result != &type_void) {
                error_at(c->source, s->token.at, "export '%s' must return num, double or void", s->token.text);
            }
            fn->exported = true;
            found = true;
        }
    }
    if (!found) error_at(c->source, c->source->text, "--shared requires an 'export var' function");
}

Program *analyze(Source *source, Module *modules, bool library) {
    Program *program = allocate(source, sizeof(*program));
    program->source = source;
    program->modules = modules;
    Stmt *entry = NULL;
    for (Module *m = modules; m; m = m->next) {
        Stmt *main_fn = declare_module(program, m);
        if (main_fn) entry = main_fn;
    }
    Checker c = {.source = source, .program = program};
    if (source->compilation->shared) {
        if (entry) error_at(source, entry->token.at, "shared libraries cannot declare main");
        specialize_exports(&c);
    } else if (entry) {
        program->entry = specialize(&c, entry, NULL, NULL);
    } else if (!library) {
        error_at(source, source->text, "missing entry point 'var main() => { ... }'");
    }

    finish_dispatches(&c);
    validate_workers(program);
    for (Function *fn = program->functions; fn; fn = fn->next) {
        if (fn->exported) check_export(program, fn->decl->token);
    }

    /* Validate the rest against a copy of the specialization list head.
       Only functions reachable from initializers or main are emitted, even at -O0. */
    Program validation = *program;
    c.program = &validation;
    c.validation_only = true;
    for (Module *m = modules; m; m = m->next) {
        validate_bodies(&c, m);
    }
    validate_workers(&validation);
    plan_memory(program);
    return program;
}
