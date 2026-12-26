#ifndef BID_PARSER_H
#define BID_PARSER_H

#include "lexer.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Param Param;
typedef struct Type Type;
typedef struct Symbol Symbol;
typedef struct Function Function;
typedef struct Module Module;
typedef struct Constructor Constructor;

typedef struct {
    Token alias;
    Param *objects;
} ImplementationPath;

typedef enum {
    EX_LITERAL, EX_NAME, EX_MEMBER, EX_STATIC, EX_CALL, EX_UNARY, EX_BINARY,
    EX_CONDITIONAL, EX_ASSIGN, EX_POSTFIX, EX_ARRAY, EX_INDEX, EX_LAMBDA
} ExprKind;

typedef enum {
    BUILTIN_NONE, BUILTIN_IMPORT, BUILTIN_PRINT, BUILTIN_ECHO, BUILTIN_LENGTH,
    BUILTIN_CONSTRUCT, BUILTIN_INVOKE, BUILTIN_LIBRARY, BUILTIN_CAST,
    BUILTIN_INTERFACE, BUILTIN_DISPATCH, BUILTIN_RESULT
} Builtin;

struct Expr {
    ExprKind kind;
    Token token;
    Expr *left;
    Expr *right;
    Expr *alternative;
    Expr *next; /* Linked arguments or array elements. */
    unsigned count;
    unsigned height;
    int64_t integer;
    double real;
    Stmt *lambda;
    bool annotation_call;
    bool known_integer;

    /* Filled by semantic analysis, separately for each specialization. */
    Type *type;
    Symbol *symbol;
    Function *target;
    Constructor *constructors;
    Module *imported;
    Builtin builtin;
    const char *format;
    const struct LibraryFunction *library;
    struct Variant *variant;
    struct Dispatch *dispatch;
};

struct Param {
    Token name;
    Param *next;
};

typedef enum {
    ST_BLOCK, ST_VAR, ST_FUNCTION, ST_EXPR, ST_RETURN, ST_YIELD, ST_IF,
    ST_LOOP, ST_DO, ST_REPEAT, ST_RANGE, ST_BREAK, ST_CONTINUE, ST_EVAL,
    ST_SWITCH, ST_CASE, ST_IMPLEMENT, ST_DEFINE
} StmtKind;

typedef enum { VIS_DEFAULT, VIS_PRIVATE, VIS_EXPORT } Visibility;

enum {
    ATTR_INLINE = 1u << 0,
    ATTR_NO_INLINE = 1u << 1,
    ATTR_HOT = 1u << 2,
    ATTR_COLD = 1u << 3,
    ATTR_TAILREC = 1u << 4
};

struct Stmt {
    StmtKind kind;
    Visibility visibility;
    Token token;
    Stmt *next;
    Stmt *body;
    Stmt *other;
    Stmt *init;
    Expr *expr;
    Expr *step;
    Param *params;
    Param *references;
    unsigned arity;
    bool is_const;
    bool is_static;
    Symbol *symbol;
    Type *object;
    Type *callable_type;
    bool is_lambda;
    bool is_annotation;
    bool is_interface;
    char optimization;
    unsigned attributes;
    Module *module; /* Lexical home of a root declaration or method. */
    ImplementationPath *path;
    Stmt *implementation;
    Function *specializations;
    Expr *base;
};

typedef enum { INPUT_PROGRAM, INPUT_MODULE, INPUT_EVAL } InputMode;

typedef struct Import {
    Expr *call;
    struct Import *next;
} Import;

Stmt *parse_program(Source *source, InputMode mode, Import **imports);

#endif
