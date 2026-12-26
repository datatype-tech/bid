#include "parser.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 512 };

typedef struct {
    Source *source;
    const char *cursor;
    Token current;
    unsigned depth;
    Import **imports;
} Parser;

static Token advance(Parser *p) {
    Token old = p->current;
    p->current = next_token(p->source, &p->cursor);
    return old;
}

static bool take(Parser *p, int kind) {
    if (p->current.kind != kind) {
        return false;
    }
    advance(p);
    return true;
}

static Token expect(Parser *p, int kind, const char *what) {
    if (p->current.kind != kind) {
        error_at(p->source, p->current.at, "expected %s, found '%s'", what, p->current.text);
    }
    return advance(p);
}

static void enter(Parser *p) {
    if (++p->depth > MAX_DEPTH) {
        error_at(p->source, p->current.at, "nesting too deep");
    }
}

/* Iterative parsing of a long left-associated chain can still create a deep
   tree. Bound it before the recursive checker, specialization and IR walks. */
static void include_child(Parser *p, Expr *expr, Expr *child) {
    if (child->height >= MAX_DEPTH) {
        error_at(p->source, expr->token.at, "expression too deeply nested");
    }
    if (child->height >= expr->height) {
        expr->height = child->height + 1;
    }
}

static Expr *new_expr(Parser *p, ExprKind kind, Token token, Expr *left) {
    Expr *expr = allocate(p->source, sizeof(*expr));
    expr->kind = kind;
    expr->token = token;
    expr->left = left;
    expr->height = 1;
    if (left) include_child(p, expr, left);
    return expr;
}

static Stmt *new_stmt(Parser *p, StmtKind kind, Token token) {
    Stmt *stmt = allocate(p->source, sizeof(*stmt));
    stmt->kind = kind;
    stmt->token = token;
    return stmt;
}

static Expr *expression(Parser *p, int minimum);
static Stmt *statement(Parser *p);
static void parameters(Parser *p, Stmt *fn);

/* Only a parameter list followed by an arrow starts a lambda. The probe
   advances a private cursor and never registers imports or builds AST nodes. */
static bool lambda_ahead(Parser *p) {
    Parser probe = *p;
    advance(&probe);
    if (probe.current.kind != ')') {
        do {
            if (!take(&probe, TK_NAME)) return false;
        } while (take(&probe, ','));
    }
    return take(&probe, ')') && probe.current.kind == TK_ARROW;
}

static void parse_items(Parser *p, Expr *list, int end) {
    Expr **tail = &list->right;
    if (take(p, end)) return;
    do {
        *tail = expression(p, 1);
        include_child(p, list, *tail);
        tail = &(*tail)->next;
        list->count++;
    } while (take(p, ','));
    expect(p, end, end == ')' ? "')'" : "']'");
}

static Expr *primary(Parser *p) {
    Token tok = p->current;
    Param *references = NULL;
    if (take(p, '[')) {
        if (p->current.kind != '&') {
            Expr *array = new_expr(p, EX_ARRAY, tok, NULL);
            parse_items(p, array, ']');
            return array;
        }
        Param **tail = &references;
        do {
            expect(p, '&', "'&' before a reference capture");
            *tail = allocate(p->source, sizeof(Param));
            (*tail)->name = expect(p, TK_NAME, "a captured name");
            tail = &(*tail)->next;
        } while (take(p, ','));
        expect(p, ']', "']'");
    }
    if (references || (tok.kind == '(' && lambda_ahead(p))) {
        Expr *expr = new_expr(p, EX_LAMBDA, tok, NULL);
        Token name = {TK_ARROW, tok.at, "lambda"};
        Stmt *fn = new_stmt(p, ST_FUNCTION, name);
        expr->lambda = fn;
        fn->references = references;
        parameters(p, fn);
        expect(p, TK_ARROW, "'=>'");
        if (p->current.kind == '{') {
            fn->body = statement(p);
        } else {
            fn->body = new_stmt(p, ST_YIELD, p->current);
            fn->body->expr = expression(p, 1);
            include_child(p, expr, fn->body->expr);
        }
        return expr;
    }
    if (take(p, '(')) {
        Expr *inner = expression(p, 1);
        expect(p, ')', "')'");
        return inner;
    }
    if (take(p, TK_NAME)) {
        return new_expr(p, EX_NAME, tok, NULL);
    }
    bool narrow = p->source->compilation->narrow;
    int64_t maximum = narrow ? INT32_MAX : INT64_MAX;
    if (tok.kind == '-' || tok.kind == '+' || tok.kind == '!') {
        advance(p);
        if (tok.kind == '-' && p->current.kind == TK_INT) {
            uint64_t magnitude = integer_magnitude(p->source, p->current);
            /* The sign belongs to a signed minimum for width inference. */
            if (magnitude == (uint64_t)INT32_MAX + 1 || magnitude == (uint64_t)INT64_MAX + 1) {
                Expr *min = new_expr(p, EX_LITERAL, advance(p), NULL);
                min->integer = magnitude > INT64_MAX ? INT64_MIN : INT32_MIN;
                if (min->integer < INT32_MIN) p->source->needs_wide = true;
                return min;
            }
        }
        return new_expr(p, EX_UNARY, tok, expression(p, 9));
    }
    Expr *literal = new_expr(p, EX_LITERAL, tok, NULL);
    switch (tok.kind) {
        case TK_INT: {
            uint64_t value = integer_magnitude(p->source, tok);
            if (value > (uint64_t)maximum) {
                error_at(p->source, tok.at, "integer exceeds i%d range",
                         narrow ? 32 : 64);
            }
            literal->integer = (int64_t)value;
            if (value > INT32_MAX) p->source->needs_wide = true;
            break;
        }
        case TK_FLOAT:
            errno = 0;
            literal->real = strtod(tok.text, NULL);
            if (errno) {
                error_at(p->source, tok.at, "floating-point literal out of range");
            }
            break;
        case TK_TRUE:
        case TK_FALSE:
            literal->integer = tok.kind == TK_TRUE;
            break;
        case TK_STRING:
            break;
        default:
            error_at(p->source, tok.at, "expected expression, found '%s'", tok.text);
    }
    advance(p);
    return literal;
}

static Expr *postfix(Parser *p) {
    Expr *expr = primary(p);
    for (;;) {
        Token tok = p->current;
        if (take(p, '(')) {
            expr = new_expr(p, EX_CALL, tok, expr);
            if (expr->left->kind == EX_NAME && !strcmp(expr->left->token.text, "import")) {
                Import *import = allocate(p->source, sizeof(*import));
                import->call = expr;
                *p->imports = import;
                p->imports = &import->next;
            }
            parse_items(p, expr, ')');
        } else if (take(p, '[')) {
            expr = new_expr(p, EX_INDEX, tok, expr);
            expr->right = expression(p, 1);
            include_child(p, expr, expr->right);
            expect(p, ']', "']'");
        } else if (take(p, '.') || take(p, TK_SCOPE)) {
            Token name = expect(p, TK_NAME, "a member name");
            expr = new_expr(p, tok.kind == '.' ? EX_MEMBER : EX_STATIC, name, expr);
        } else if (take(p, TK_INC) || take(p, TK_DEC)) {
            expr = new_expr(p, EX_POSTFIX, tok, expr);
        } else {
            return expr;
        }
    }
}

static int precedence(int kind) {
    switch (kind) {
        case '=': case TK_ADD_SET: case TK_SUB_SET: case TK_MUL_SET:
        case TK_DIV_SET: case TK_MOD_SET: return 1;
        case '?': return 2;
        case TK_OR: return 3;
        case TK_AND: return 4;
        case TK_EQ: case TK_NE: return 5;
        case '<': case '>': case TK_LE: case TK_GE: return 6;
        case '+': case '-': return 7;
        case '*': case '/': case '%': return 8;
        default: return 0;
    }
}

static Expr *expression(Parser *p, int minimum) {
    enter(p);
    Expr *left = postfix(p);
    int prec;
    while ((prec = precedence(p->current.kind)) >= minimum) {
        Token op = advance(p);
        if (op.kind == '?') {
            left = new_expr(p, EX_CONDITIONAL, op, left);
            left->right = expression(p, 1);
            expect(p, ':', "':' in conditional expression");
            left->alternative = expression(p, 1);
            include_child(p, left, left->alternative);
        } else {
            bool assign = prec == 1;
            left = new_expr(p, assign ? EX_ASSIGN : EX_BINARY, op, left);
            left->right = expression(p, prec + !assign);
        }
        include_child(p, left, left->right);
    }
    p->depth--;
    return left;
}

static void parameters(Parser *p, Stmt *fn) {
    expect(p, '(', "'('");
    Param **tail = &fn->params;
    if (!take(p, ')')) {
        do {
            Token param = expect(p, TK_NAME, "a parameter name");
            for (Param *prev = fn->params; prev; prev = prev->next) {
                if (strcmp(param.text, prev->name.text) == 0) {
                    error_at(p->source, param.at, "duplicate parameter '%s'", param.text);
                }
            }
            *tail = allocate(p->source, sizeof(Param));
            (*tail)->name = param;
            tail = &(*tail)->next;
            fn->arity++;
        } while (take(p, ','));
        expect(p, ')', "')'");
    }
}

static Stmt *function_declaration(Parser *p, Token name, bool is_static, StmtKind kind) {
    Stmt *fn = new_stmt(p, kind, name);
    fn->is_static = is_static;
    parameters(p, fn);
    if (kind == ST_FUNCTION && take(p, TK_EXTENDS)) {
        Expr **tail = &fn->base;
        do {
            Token base = expect(p, TK_NAME, "a base object");
            *tail = new_expr(p, EX_NAME, base, NULL);
            while (take(p, '.')) {
                Token part = expect(p, TK_NAME, "a base object member");
                *tail = new_expr(p, EX_MEMBER, part, *tail);
            }
            tail = &(*tail)->next;
        } while (take(p, ','));
    }
    if (!fn->base && kind == ST_FUNCTION && take(p, ';')) {
        return fn; /* Interface member, to be bound after import resolution. */
    }
    expect(p, TK_ARROW, "'=>'");
    if (fn->base && p->current.kind != '{') {
        error_at(p->source, name.at, "extends requires an object body");
    }
    if (p->current.kind == '{') {
        fn->body = statement(p);
    } else {
        fn->body = new_stmt(p, ST_YIELD, p->current);
        fn->body->expr = expression(p, 1);
        expect(p, ';', "';'");
    }
    return fn;
}

static Stmt *named_declaration(Parser *p, Token name, bool constant, bool is_static) {
    if (p->current.kind == '(') {
        if (constant) error_at(p->source, name.at, "const requires a value definition");
        return function_declaration(p, name, is_static, ST_FUNCTION);
    }
    if (is_static) error_at(p->source, name.at, "static requires a method");
    Stmt *var = new_stmt(p, ST_VAR, name);
    var->is_const = constant;
    expect(p, '=', "'='");
    var->expr = expression(p, 1);
    expect(p, ';', "';'");
    return var;
}

static Stmt *implementation(Parser *p) {
    ImplementationPath *path = allocate(p->source, sizeof(*path));
    path->alias = expect(p, TK_NAME, "an imported module alias");
    expect(p, '.', "'.'");
    Param **tail = &path->objects;
    Token member = expect(p, TK_NAME, "an object name");
    bool is_static;
    do {
        *tail = allocate(p->source, sizeof(Param));
        (*tail)->name = member;
        tail = &(*tail)->next;
        is_static = take(p, TK_SCOPE);
        if (!is_static) expect(p, '.', "'.' or '::'");
        member = expect(p, TK_NAME, "a member name");
    } while (!is_static && (p->current.kind == '.' || p->current.kind == TK_SCOPE));
    Stmt *stmt = function_declaration(p, member, is_static, ST_IMPLEMENT);
    stmt->path = path;
    return stmt;
}

static Stmt *declaration(Parser *p) {
    bool constant = take(p, TK_CONST);
    bool is_static = take(p, TK_STATIC);
    Token name = expect(p, TK_NAME, "a definition name");
    return named_declaration(p, name, constant, is_static);
}

static bool apply_function_attribute(Parser *p, Stmt *fn, Expr *call) {
    Token name = call->token;
    static const struct {
        const char *name;
        unsigned flag;
        unsigned conflict;
    } hints[] = {
        {"inline", ATTR_INLINE, ATTR_NO_INLINE},
        {"noInline", ATTR_NO_INLINE, ATTR_INLINE},
        {"hot", ATTR_HOT, ATTR_COLD},
        {"cold", ATTR_COLD, ATTR_HOT},
        {"tailrec", ATTR_TAILREC, 0}
    };
    for (size_t i = 0; i < sizeof(hints) / sizeof(hints[0]); i++) {
        if (strcmp(name.text, hints[i].name)) continue;
        if (call->count) error_at(p->source, name.at, "@%s takes no arguments", name.text);
        if (fn->attributes & hints[i].flag) {
            error_at(p->source, name.at, "duplicate @%s annotation", name.text);
        }
        if (fn->attributes & hints[i].conflict) {
            error_at(p->source, name.at, "conflicting function annotation @%s", name.text);
        }
        fn->attributes |= hints[i].flag;
        return true;
    }
    if (!strcmp(name.text, "noOptimize") || !strcmp(name.text, "optimize")) {
        if (fn->optimization) error_at(p->source, name.at, "duplicate optimization annotation");
        if (!strcmp(name.text, "noOptimize")) {
            if (call->count) error_at(p->source, name.at, "@noOptimize takes no arguments");
            fn->optimization = '0';
        } else {
            Expr *arg = call->right;
            if (call->count != 1 || arg->kind != EX_LITERAL || arg->token.kind != TK_STRING ||
                strlen(arg->token.text) != 2 || arg->token.text[0] != 'O' ||
                !strchr("0123sz", arg->token.text[1])) {
                error_at(p->source, name.at, "@optimize expects O0, O1, O2, O3, Os or Oz as a string");
            }
            fn->optimization = arg->token.text[1];
        }
        return true;
    }
    return false;
}

/* Lower @trace(args) to trace(args, (params) => body). The outer annotation
   sees the callable produced by the next layer, with the original arity. */
static Stmt *annotated_declaration(Parser *p) {
    enter(p);
    Token name = expect(p, TK_NAME, "an annotation name");
    Expr *callee = new_expr(p, EX_NAME, name, NULL);
    while (take(p, '.')) {
        Token part = expect(p, TK_NAME, "an annotation member");
        callee = new_expr(p, EX_MEMBER, part, callee);
    }
    Expr *call = new_expr(p, EX_CALL, name, callee);
    call->annotation_call = true;
    if (take(p, '(')) parse_items(p, call, ')');
    Stmt *fn;
    if (take(p, '@')) {
        fn = annotated_declaration(p);
    } else {
        expect(p, TK_VAR, "a function declaration after annotation");
        fn = declaration(p);
    }
    p->depth--;
    if (fn->kind != ST_FUNCTION || !fn->body) {
        error_at(p->source, name.at, "annotations require a function body");
    }
    bool simple = callee->kind == EX_NAME;
    if (simple && !strcmp(name.text, "interface")) {
        if (call->count || fn->is_interface || fn->base || fn->arity || fn->body->kind != ST_BLOCK ||
            !fn->body->body || !strcmp(fn->token.text, "main")) {
            error_at(p->source, name.at, "expected @interface on a nonempty object declaration");
        }
        fn->is_interface = true;
        return fn;
    }
    if (simple && !strcmp(name.text, "annotation")) {
        if (call->count || !fn->arity || fn->is_annotation || !strcmp(fn->token.text, "main")) {
            error_at(p->source, name.at, "invalid @annotation registration, expected an action parameter");
        }
        fn->is_annotation = true;
        return fn;
    }
    if (simple && apply_function_attribute(p, fn, call)) {
        if (fn->optimization == '0' && (fn->attributes & ATTR_INLINE)) {
            error_at(p->source, name.at, "@inline conflicts with disabled optimization");
        }
        return fn;
    }
    Token action = {TK_ARROW, fn->token.at, "action"};
    Stmt *body = new_stmt(p, ST_FUNCTION, action);
    body->params = fn->params;
    body->arity = fn->arity;
    body->body = fn->body;
    Expr **last = &call->right;
    while (*last) last = &(*last)->next;
    *last = new_expr(p, EX_LAMBDA, action, NULL);
    (*last)->lambda = body;
    call->count++;
    fn->body = new_stmt(p, ST_YIELD, name);
    fn->body->expr = call;
    return fn;
}

static Stmt *macro_declaration(Parser *p) {
    expect(p, '(', "'('");
    Token name = expect(p, TK_STRING, "a literal macro name");
    if (!valid_identifier(name.text)) {
        error_at(p->source, name.at, "invalid macro name '%s'", name.text);
    }
    name.kind = TK_NAME;
    Stmt *stmt = new_stmt(p, ST_DEFINE, name);
    expect(p, ',', "','");
    stmt->expr = expression(p, 1);
    expect(p, ')', "')'");
    expect(p, ';', "';'");
    return stmt;
}

/* Contextual prefixes keep existing identifiers such as export(x) valid. */
static Visibility visibility(Parser *p) {
    if (p->current.kind != TK_NAME) return VIS_DEFAULT;
    Visibility result = !strcmp(p->current.text, "private") ? VIS_PRIVATE :
                        !strcmp(p->current.text, "export") ? VIS_EXPORT : VIS_DEFAULT;
    if (result == VIS_DEFAULT) return result;
    Parser probe = *p;
    advance(&probe);
    int kind = probe.current.kind;
    return kind == TK_VAR || kind == TK_CONST || kind == TK_DEFINE || kind == '@' ? result : VIS_DEFAULT;
}

static Stmt *visible_declaration(Parser *p) {
    Visibility access = visibility(p);
    if (access != VIS_DEFAULT) advance(p);
    Stmt *decl;
    if (take(p, TK_DEFINE)) {
        decl = macro_declaration(p);
    } else if (take(p, '@')) {
        decl = annotated_declaration(p);
    } else if (take(p, TK_CONST)) {
        Token name = expect(p, TK_NAME, "a constant name");
        decl = named_declaration(p, name, true, false);
    } else {
        expect(p, TK_VAR, "a root declaration starting with 'var', 'const', 'define' or 'implement'");
        decl = declaration(p);
    }
    decl->visibility = access;
    return decl;
}

static Expr *parenthesized(Parser *p) {
    expect(p, '(', "'('");
    Expr *expr = expression(p, 1);
    expect(p, ')', "')'");
    return expr;
}

static Stmt *parse_for(Parser *p, Token tok) {
    expect(p, '(', "'('");
    Stmt *loop = new_stmt(p, ST_LOOP, tok);
    if (take(p, '!')) {
        loop->kind = ST_REPEAT;
        loop->expr = expression(p, 1);
    } else {
        /* A bare name declares a loop variable only when followed by 'in'.
           Classic headers such as for (i = 0; ...; ...) keep using the outer i. */
        Parser probe = *p;
        bool shorthand = take(&probe, TK_NAME) && probe.current.kind == TK_IN;
        if (shorthand || take(p, TK_VAR) || p->current.kind == TK_CONST) {
            bool constant = take(p, TK_CONST);
            Token name = expect(p, TK_NAME, "a loop definition name");
            if (take(p, TK_IN)) {
                loop->kind = ST_RANGE;
                loop->init = new_stmt(p, ST_VAR, name);
                loop->init->is_const = constant;
                loop->expr = expression(p, 1);
                /* A range with an upper bound is numeric. An unbounded
                   header uses the existing array/collection snapshot path. */
                if (p->current.kind == TK_RANGE || p->current.kind == TK_RANGE_INCLUSIVE) {
                    loop->token = advance(p);
                    loop->step = expression(p, 1);
                }
                expect(p, ')', "')'");
                loop->body = statement(p);
                return loop;
            }
            loop->init = named_declaration(p, name, constant, false);
        } else if (!take(p, ';')) {
            loop->init = new_stmt(p, ST_EXPR, p->current);
            loop->init->expr = expression(p, 1);
            expect(p, ';', "';'");
        }
        if (!take(p, ';')) {
            loop->expr = expression(p, 1);
            expect(p, ';', "';'");
        }
        if (p->current.kind != ')') {
            loop->step = expression(p, 1);
        }
    }
    expect(p, ')', "')'");
    loop->body = statement(p);
    return loop;
}

static Stmt *parse_switch(Parser *p, Token token) {
    Stmt *stmt = new_stmt(p, ST_SWITCH, token);
    stmt->expr = parenthesized(p);
    expect(p, '{', "'{'");
    Stmt **tail = &stmt->body;
    while (!take(p, '}')) {
        Token label = p->current;
        Stmt *branch = new_stmt(p, ST_CASE, label);
        if (take(p, TK_CASE)) {
            branch->expr = expression(p, 1);
        } else {
            expect(p, TK_DEFAULT, "'case' or 'default'");
        }
        expect(p, ':', "':' after switch label");
        Stmt **body = &branch->body;
        while (p->current.kind != TK_CASE && p->current.kind != TK_DEFAULT &&
               p->current.kind != '}') {
            *body = statement(p);
            body = &(*body)->next;
        }
        *tail = branch;
        tail = &branch->next;
    }
    return stmt;
}

static Stmt *statement_inner(Parser *p) {
    Token tok = p->current;
    if (take(p, '{')) {
        Stmt *block = new_stmt(p, ST_BLOCK, tok);
        Stmt **tail = &block->body;
        while (!take(p, '}')) {
            if (p->current.kind == TK_END) {
                error_at(p->source, p->current.at, "expected '}' to close block");
            }
            *tail = statement(p);
            tail = &(*tail)->next;
        }
        return block;
    }
    if (tok.kind == TK_VAR || tok.kind == TK_CONST || tok.kind == TK_DEFINE || tok.kind == '@' || visibility(p)) {
        return visible_declaration(p);
    }
    if (take(p, TK_IF) || take(p, TK_WHILE)) {
        Stmt *stmt = new_stmt(p, tok.kind == TK_IF ? ST_IF : ST_LOOP, tok);
        stmt->expr = parenthesized(p);
        stmt->body = statement(p);
        if (tok.kind == TK_IF && take(p, TK_ELSE)) {
            stmt->other = statement(p);
        }
        return stmt;
    }
    if (take(p, TK_FOR)) {
        return parse_for(p, tok);
    }
    if (take(p, TK_SWITCH)) {
        return parse_switch(p, tok);
    }
    if (take(p, TK_DO)) {
        Stmt *loop = new_stmt(p, ST_DO, tok);
        loop->body = statement(p);
        expect(p, TK_WHILE, "'while'");
        loop->expr = parenthesized(p);
        expect(p, ';', "';'");
        return loop;
    }
    Stmt *stmt;
    if (take(p, TK_BREAK) || take(p, TK_CONTINUE)) {
        stmt = new_stmt(p, tok.kind == TK_BREAK ? ST_BREAK : ST_CONTINUE, tok);
    } else if (take(p, TK_RETURN)) {
        stmt = new_stmt(p, ST_RETURN, tok);
        if (p->current.kind != ';' && p->current.kind != TK_IF) {
            stmt->expr = expression(p, 1);
        }
    } else {
        stmt = new_stmt(p, ST_EXPR, tok);
        stmt->expr = expression(p, 1);
    }
    if (stmt->kind != ST_EXPR && take(p, TK_IF)) {
        /* Keep the jump token to distinguish the lexical order of imports
           when the cached tree is read back. Execution is an ordinary if. */
        Stmt *guard = new_stmt(p, ST_IF, tok);
        guard->body = stmt;
        guard->expr = expression(p, 1);
        stmt = guard;
    }
    expect(p, ';', "';'");
    return stmt;
}

static Stmt *statement(Parser *p) {
    enter(p);
    Stmt *stmt = statement_inner(p);
    p->depth--;
    return stmt;
}

Stmt *parse_program(Source *source, InputMode mode, Import **imports) {
    validate_encoding(source);
    Parser p = {.source = source, .cursor = source->text, .imports = imports};
    advance(&p);
    if (p.current.kind == TK_END) {
        error_at(source, p.current.at, "empty source");
    }
    if (mode == INPUT_MODULE || (mode == INPUT_PROGRAM &&
        (p.current.kind == TK_VAR || p.current.kind == TK_CONST || p.current.kind == TK_IMPLEMENT ||
         p.current.kind == TK_DEFINE || p.current.kind == '@' || visibility(&p)))) {
        Stmt *roots = NULL;
        Stmt **tail = &roots;
        while (p.current.kind != TK_END) {
            if (take(&p, TK_IMPLEMENT)) {
                *tail = implementation(&p);
            } else {
                *tail = visible_declaration(&p);
            }
            tail = &(*tail)->next;
        }
        return roots;
    }

    /* Legacy expression files use the same entry and type checks as main. */
    Token tok = {TK_NAME, p.current.at, "main"};
    Stmt *main_fn = new_stmt(&p, ST_FUNCTION, tok);
    main_fn->body = new_stmt(&p, mode == INPUT_EVAL ? ST_EVAL : ST_RETURN, p.current);
    main_fn->body->expr = expression(&p, 1);
    take(&p, ';');
    expect(&p, TK_END, "end of file");
    return main_fn;
}
