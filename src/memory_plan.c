#include "memory_plan.h"
#include "library.h"

#include <string.h>

/* Flow from a local name to an alias or a specialized function parameter.
   Store reverse edges so a single worklist also handles recursive calls. */
typedef struct FlowInput {
    Symbol *source;
    struct FlowInput *next;
} FlowInput;

typedef struct {
    Program *program;
    Function *function;
    Symbol *pending;
} Planner;

static bool collection(Symbol *symbol) {
    return symbol && symbol->type->handle && iterable_item(symbol->type);
}

static void escape(Planner *plan, Symbol *symbol) {
    if (!collection(symbol) || symbol->escapes) return;
    symbol->escapes = true;
    symbol->pending_next = plan->pending;
    plan->pending = symbol;
}

static void flow(Planner *plan, Symbol *source, Symbol *dest) {
    if (!collection(source)) return;
    if (!collection(dest) || dest->boxed || dest->global || dest->is_field) {
        escape(plan, source);
        return;
    }
    FlowInput *edge = allocate(plan->program->source, sizeof(*edge));
    edge->source = source;
    edge->next = dest->inputs;
    dest->inputs = edge;
}

static void inspect(Planner *plan, Expr *expr) {
    if (!expr) return;
    if (expr->kind == EX_NAME) escape(plan, expr->symbol);
    if (expr->kind == EX_LAMBDA) {
        for (Symbol *s = expr->type->captures; s; s = s->next) {
            escape(plan, s->capture_from);
        }
        return;
    }
    /* Collection methods may store scalar elements but never the receiver. */
    bool direct = expr->library && !strcmp(expr->library->module, "collections") &&
                  expr->left->left && expr->left->left->kind == EX_NAME &&
                  collection(expr->left->left->symbol);
    if (!direct) inspect(plan, expr->left);
    Function *target = expr->kind == EX_CALL && expr->builtin == BUILTIN_NONE
                       ? expr->target : NULL;
    unsigned i = 0;
    for (Expr *arg = expr->right; arg; arg = arg->next, i++) {
        /* A tail argument can live across the next execution of its own
           declaration. It must not alias the loop's reusable buffer. */
        if (target && i < target->decl->arity && arg->kind == EX_NAME &&
            (!target->tail_call || target != plan->function || arg->symbol == target->params[i])) {
            flow(plan, arg->symbol, target->params[i]);
        } else {
            inspect(plan, arg);
        }
    }
    inspect(plan, expr->alternative);
}

static void inspect_body(Planner *plan, Function *fn, Stmt *head) {
    for (Stmt *s = head; s; s = s->next) {
        inspect_body(plan, fn, s->init);
        Expr *value = s->expr;
        /* The range snapshot is hidden from the program and cannot escape. */
        if (s->kind == ST_RANGE && value->type->handle) {
            Symbol *snapshot = allocate(plan->program->source, sizeof(*snapshot));
            snapshot->name = "range.snapshot";
            snapshot->index = plan->program->symbol_count++;
            snapshot->type = value->type;
            snapshot->local_next = fn->collections;
            fn->collections = snapshot;
            s->symbol = snapshot;
        }
        if (s->kind == ST_VAR && value && collection(s->symbol) && !s->symbol->boxed &&
            value->library && !strcmp(value->library->symbol, "bid_collections_create")) {
            s->symbol->local_next = fn->collections;
            fn->collections = s->symbol;
        }
        if (s->kind == ST_VAR && value && value->kind == EX_NAME) {
            flow(plan, value->symbol, s->symbol);
        } else if (!(s->kind == ST_RANGE && value->kind == EX_NAME)) {
            inspect(plan, value);
        }
        inspect(plan, s->step);
        inspect_body(plan, fn, s->body);
        inspect_body(plan, fn, s->other);
    }
}

void plan_memory(Program *program) {
    Planner plan = {.program = program};
    for (Function *fn = program->functions; fn; fn = fn->next) {
        plan.function = fn;
        for (unsigned i = 0; i < fn->decl->arity; i++) {
            if (fn->params[i]->boxed) escape(&plan, fn->params[i]);
        }
        inspect_body(&plan, fn, fn->body);
    }
    while (plan.pending) {
        Symbol *dest = plan.pending;
        plan.pending = dest->pending_next;
        for (FlowInput *input = dest->inputs; input; input = input->next) {
            escape(&plan, input->source);
        }
    }
    for (Function *fn = program->functions; fn; fn = fn->next) {
        for (Symbol *s = fn->collections; s; s = s->local_next) {
            s->local_collection = !s->escapes;
        }
    }
}
