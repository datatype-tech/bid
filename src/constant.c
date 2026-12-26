#include "constant.h"
#include "sema.h"

#include <string.h>

typedef struct {
    int64_t integer;
    double real;
    const char *text;
} Value;

/* Match LLVM add/sub/mul without relying on C signed overflow or converting
   an out-of-range unsigned value to a signed implementation-defined result. */
static Value wrap_width(bool wide, uint64_t raw) {
    int64_t maximum = wide ? INT64_MAX : INT32_MAX;
    int64_t low = (int64_t)(raw & (uint64_t)maximum);
    bool negative = (raw & ((uint64_t)maximum + 1)) != 0;
    return (Value){.integer = negative ? low - maximum - 1 : low};
}

/* Every branch must be a constant expression, including short-circuited arms. */
static void require_constant(Source *source, Expr *expr) {
    if (expr->kind == EX_LITERAL) return;
    if (expr->kind != EX_UNARY && expr->kind != EX_BINARY && expr->kind != EX_CONDITIONAL) {
        error_at(source, expr->token.at, "define requires a constant expression");
    }
    require_constant(source, expr->left);
    if (expr->right) require_constant(source, expr->right);
    if (expr->alternative) require_constant(source, expr->alternative);
}

static Value evaluate(Source *source, Expr *expr) {
    if (expr->kind == EX_LITERAL) {
        return (Value){expr->integer, expr->real, expr->token.text};
    }
    Value a = evaluate(source, expr->left);
    int op = expr->token.kind;
    if (expr->kind == EX_CONDITIONAL) {
        Expr *selected = a.integer ? expr->right : expr->alternative;
        Value value = evaluate(source, selected);
        if (expr->type == &type_double && selected->type == &type_num) {
            value.real = (double)value.integer;
        }
        return value;
    }
    if (expr->kind == EX_UNARY) {
        if (op == '!') return (Value){.integer = !a.integer};
        if (op == '+') return a;
        if (expr->type == &type_double) return (Value){.real = -a.real};
        return wrap_width(source->compilation->wide, 0u - (uint64_t)a.integer);
    }
    if ((op == TK_AND && !a.integer) || (op == TK_OR && a.integer)) return a;
    Value b = evaluate(source, expr->right);
    if (op == TK_AND || op == TK_OR) return b;
    if (expr->left->type == &type_str) {
        if (op == '+') return (Value){.text = join(source, a.text, b.text)};
        bool equal = strcmp(a.text, b.text) == 0;
        return (Value){.integer = op == TK_EQ ? equal : !equal};
    }
    if (expr->left->type == &type_double || expr->right->type == &type_double) {
        double x = expr->left->type == &type_double ? a.real : (double)a.integer;
        double y = expr->right->type == &type_double ? b.real : (double)b.integer;
        switch (op) {
            case TK_EQ: return (Value){.integer = x == y};
            case TK_NE: return (Value){.integer = x != y};
            case TK_LE: return (Value){.integer = x <= y};
            case TK_GE: return (Value){.integer = x >= y};
            case '<': return (Value){.integer = x < y};
            case '>': return (Value){.integer = x > y};
            case '+': return (Value){.real = x + y};
            case '-': return (Value){.real = x - y};
            case '*': return (Value){.real = x * y};
            case '/':
                if (y == 0) error_at(source, expr->token.at, "division by zero in define");
                return (Value){.real = x / y};
        }
    }
    /* Comparing integers through binary64 loses precision above 2^53. */
    uint64_t u = (uint64_t)a.integer, v = (uint64_t)b.integer;
    switch (op) {
        case TK_EQ: return (Value){.integer = a.integer == b.integer};
        case TK_NE: return (Value){.integer = a.integer != b.integer};
        case TK_LE: return (Value){.integer = a.integer <= b.integer};
        case TK_GE: return (Value){.integer = a.integer >= b.integer};
        case '<': return (Value){.integer = a.integer < b.integer};
        case '>': return (Value){.integer = a.integer > b.integer};
        case '+': return wrap_width(source->compilation->wide, u + v);
        case '-': return wrap_width(source->compilation->wide, u - v);
        case '*': return wrap_width(source->compilation->wide, u * v);
        case '/': case '%':
            if (!b.integer) error_at(source, expr->token.at, "division by zero in define");
            if (a.integer == (source->compilation->wide ? INT64_MIN : INT32_MIN) && b.integer == -1) {
                error_at(source, expr->token.at, "integer division overflow in define");
            }
            return (Value){.integer = op == '/' ? a.integer / b.integer : a.integer % b.integer};
        default:
            error_at(source, expr->token.at, "unsupported operation in define");
    }
}

Expr *fold_constant(Source *source, Expr *expr) {
    require_constant(source, expr);
    Value value = evaluate(source, expr);
    Expr *literal = allocate(source, sizeof(*literal));
    literal->kind = EX_LITERAL;
    literal->type = expr->type;
    literal->integer = value.integer;
    literal->real = value.real;
    literal->token.at = expr->token.at;
    literal->token.text = value.text ? value.text : "constant";
    if (expr->type == &type_str) literal->token.kind = TK_STRING;
    else if (expr->type == &type_double) literal->token.kind = TK_FLOAT;
    else if (expr->type == &type_bool) literal->token.kind = value.integer ? TK_TRUE : TK_FALSE;
    else literal->token.kind = TK_INT;
    return literal;
}

/* In auto mode evaluate i32 operands in i64 before choosing the final ABI.
   Explicit modes retain the same wrapping rules as the runtime. */
void infer_integer(Expr *expr, bool wide) {
    expr->known_integer = false;
    if (expr->kind == EX_LITERAL) {
        expr->known_integer = expr->token.kind == TK_INT;
        return;
    }
    if ((expr->kind == EX_NAME || expr->kind == EX_MEMBER) && expr->symbol &&
        expr->symbol->integer_initializer) {
        expr->integer = expr->symbol->integer_initializer->integer;
        expr->known_integer = true;
        return;
    }
    if (expr->builtin == BUILTIN_LENGTH && expr->left->left->type->element) {
        expr->integer = expr->left->left->type->length;
        expr->known_integer = true;
        return;
    }
    if (expr->kind == EX_CONDITIONAL && expr->left->kind == EX_LITERAL) {
        Expr *selected = expr->left->integer ? expr->right : expr->alternative;
        expr->integer = selected->integer;
        expr->known_integer = selected->known_integer;
        return;
    }
    if (expr->builtin == BUILTIN_CAST && expr->right->type == &type_num) {
        expr->integer = expr->right->integer;
        expr->known_integer = expr->right->known_integer;
        return;
    }
    if (expr->kind != EX_BINARY && expr->kind != EX_UNARY) return;
    if (!expr->left->known_integer || (expr->right && !expr->right->known_integer)) return;
    int64_t a = expr->left->integer, b = expr->right ? expr->right->integer : 0;
    uint64_t x = (uint64_t)a, y = (uint64_t)b, result;
    switch (expr->token.kind) {
        case '+': result = x + y; break;
        case '-': result = expr->right ? x - y : 0u - x; break;
        case '*': result = x * y; break;
        case '/': case '%':
            if (!b || (a == (wide ? INT64_MIN : INT32_MIN) && b == -1)) return;
            result = (uint64_t)(expr->token.kind == '/' ? a / b : a % b);
            break;
        default: return;
    }
    expr->integer = wrap_width(wide, result).integer;
    expr->known_integer = true;
}
