#include "worker.h"
#include "library.h"

#include <string.h>

/* A worker can share immutable strings and atomic numbers with its creator.
   Local arrays contain scalar values and are copied with the environment. */
static void check_environment(Source *source, Type *type, Token use) {
    if (type->method_owner && !type->callable->is_static) {
        error_at(source, use.at, "worker cannot share a bound receiver");
    }
    for (Symbol *s = type->captures; s; s = s->next) {
        Type *value = s->type;
        while (value->result_value) value = value->result_value;
        if (s->by_reference || value->decl || value->callable ||
            (value->handle && value->handle != 'A')) {
            error_at(source, use.at, "unsafe worker capture '%s'", s->name);
        }
    }
}

static void check_expressions(Source *source, Expr *head) {
    for (Expr *e = head; e; e = e->next) {
        if (e->symbol && e->symbol->global && !is_module(e->symbol->type) && !e->symbol->constant) {
            error_at(source, e->token.at, "worker cannot access global '%s' directly", e->symbol->name);
        }
        if (e->builtin == BUILTIN_CONSTRUCT || e->builtin == BUILTIN_DISPATCH ||
            e->builtin == BUILTIN_INTERFACE || e->kind == EX_LAMBDA ||
            (e->type && e->type->method_owner && !e->type->callable->is_static)) {
            error_at(source, e->token.at, "worker requires a scalar computation");
        }
        if (e->library) {
            const char *module = e->library->module;
            if (strcmp(module, "atomic") && strcmp(module, "math") && strcmp(module, "string") &&
                strcmp(module, "time") && strcmp(module, "std")) {
                error_at(source, e->token.at, "worker cannot call std.%s", module);
            }
        }
        if (e->target) e->target->worker = true;
        check_expressions(source, e->left);
        check_expressions(source, e->right);
        check_expressions(source, e->alternative);
    }
}

static void check_statements(Source *source, Stmt *head) {
    for (Stmt *s = head; s; s = s->next) {
        check_expressions(source, s->expr);
        check_expressions(source, s->step);
        check_statements(source, s->init);
        check_statements(source, s->body);
        check_statements(source, s->other);
    }
}

/* Inspect the transitive call graph after specialization, including recursive
   edges. Marking each function once keeps the walk independent of call depth. */
void validate_workers(Program *program) {
    bool changed;
    do {
        changed = false;
        for (Function *f = program->functions; f; f = f->next) {
            if (!f->worker || f->worker_checked) continue;
            Stmt *definition = f->decl->implementation ? f->decl->implementation : f->decl;
            Source *source = definition->module->source;
            if (f->decl->callable_type) {
                check_environment(source, f->decl->callable_type, definition->token);
            }
            check_statements(source, f->body);
            f->worker_checked = true;
            changed = true;
        }
    } while (changed);
}
