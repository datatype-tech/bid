#ifndef BID_LEXER_H
#define BID_LEXER_H

#include "source.h"

#include <stdint.h>

/* Single-character punctuation uses its ASCII code. */
enum {
    TK_END = 0, TK_NAME = 256, TK_INT, TK_FLOAT, TK_STRING,
    TK_VAR, TK_CONST, TK_STATIC, TK_TRUE, TK_FALSE, TK_IF, TK_ELSE,
    TK_FOR, TK_IN, TK_WHILE, TK_DO, TK_BREAK, TK_CONTINUE, TK_RETURN,
    TK_SWITCH, TK_CASE, TK_DEFAULT, TK_IMPLEMENT, TK_DEFINE, TK_EXTENDS,
    TK_ARROW, TK_SCOPE, TK_EQ, TK_NE, TK_LE, TK_GE, TK_AND, TK_OR,
    TK_RANGE, TK_RANGE_INCLUSIVE,
    TK_INC, TK_DEC, TK_ADD_SET, TK_SUB_SET, TK_MUL_SET, TK_DIV_SET, TK_MOD_SET
};

typedef struct {
    int kind;
    const char *at;
    const char *text;
} Token;

bool identifier_start(unsigned char c);
bool valid_identifier(const char *text);
Token next_token(Source *source, const char **cursor);
uint64_t integer_magnitude(Source *source, Token token);

#endif
