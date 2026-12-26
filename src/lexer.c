#include "lexer.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *text;
    int kind;
} Spelling;

static const Spelling keywords[] = {
    {"var", TK_VAR}, {"const", TK_CONST}, {"static", TK_STATIC}, {"true", TK_TRUE},
    {"false", TK_FALSE}, {"if", TK_IF}, {"else", TK_ELSE}, {"for", TK_FOR},
    {"while", TK_WHILE}, {"do", TK_DO}, {"break", TK_BREAK}, {"continue", TK_CONTINUE},
    {"return", TK_RETURN}, {"in", TK_IN}, {"switch", TK_SWITCH},
    {"case", TK_CASE}, {"default", TK_DEFAULT}, {"implement", TK_IMPLEMENT},
    {"define", TK_DEFINE}, {"extends", TK_EXTENDS}, {NULL, 0}
};

static const Spelling pairs[] = {
    {"=>", TK_ARROW}, {"::", TK_SCOPE}, {"==", TK_EQ}, {"!=", TK_NE},
    {"<=", TK_LE}, {">=", TK_GE}, {"&&", TK_AND}, {"||", TK_OR},
    {"++", TK_INC}, {"--", TK_DEC}, {"+=", TK_ADD_SET}, {"-=", TK_SUB_SET},
    {"*=", TK_MUL_SET}, {"/=", TK_DIV_SET}, {"%=", TK_MOD_SET}, {NULL, 0}
};

bool identifier_start(unsigned char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool valid_identifier(const char *text) {
    if (!identifier_start(*text)) return false;
    for (const char *p = text + 1; *p; p++) {
        if (!identifier_start(*p) && !isdigit((unsigned char)*p)) return false;
    }
    for (const Spelling *word = keywords; word->text; word++) {
        if (!strcmp(text, word->text)) return false;
    }
    return true;
}

static const char *skip_space(Source *source, const char *p) {
    for (;;) {
        while ((unsigned char)*p < 0x80 && isspace((unsigned char)*p)) {
            p++;
        }
        if (p[0] == '/' && p[1] == '/') {
            p += strcspn(p, "\n");
        } else if (p[0] == '/' && p[1] == '*') {
            const char *end = strstr(p + 2, "*/");
            if (!end) {
                error_at(source, p, "unterminated comment");
            }
            p = end + 2;
        } else {
            return p;
        }
    }
}

static Token string_token(Source *source, const char *at, const char **cursor) {
    const char *p = at + 1;
    while (*p != '"') {
        if (!*p || *p == '\n' || *p == '\r') {
            error_at(source, at, "unterminated string");
        }
        if (*p == '\\') {
            p++;
            if (!*p || !strchr("nrt\\\"", *p)) {
                error_at(source, p - 1, "unknown escape sequence");
            }
        }
        p++;
    }
    char *text = allocate(source, (size_t)(p - at));
    char *out = text;
    for (const char *q = at + 1; q < p; q++) {
        if (*q == '\\') {
            q++;
            *out++ = *q == 'n' ? '\n' : *q == 'r' ? '\r' : *q == 't' ? '\t' : *q;
        } else {
            *out++ = *q;
        }
    }
    *cursor = p + 1;
    return (Token){TK_STRING, at, text};
}

/* Character literals have exactly the same static type as integer literals.
   The input is already valid UTF-8, so only the code point count needs checking. */
static Token character_token(Source *source, const char *at, const char **cursor) {
    const unsigned char *p = (const unsigned char *)at + 1;
    if (!*p || *p == '\n' || *p == '\r' || *p == '\'') {
        error_at(source, at, "character literal expects one code point");
    }
    unsigned value = *p++;
    if (value == '\\') {
        switch (*p) {
            case 'n': value = '\n'; break;
            case 't': value = '\t'; break;
            case 'r': value = '\r'; break;
            case '0': value = 0; break;
            case '\\': case '\'': case '"': value = *p; break;
            default: error_at(source, (const char *)p - 1, "unknown character escape");
        }
        p++;
    } else if (value >= 0x80) {
        value &= value < 0xe0 ? 0x1f : value < 0xf0 ? 0x0f : 0x07;
        while ((*p & 0xc0) == 0x80) value = (value << 6) | (*p++ & 0x3f);
    }
    if (*p != '\'') error_at(source, at, "character literal expects one code point and a closing quote");
    *cursor = (const char *)p + 1;
    char decimal[12];
    int length = snprintf(decimal, sizeof(decimal), "%u", value);
    return (Token){TK_INT, at, copy_text(source, decimal, (size_t)length)};
}

static unsigned integer_base(const char *text) {
    if (*text == '0') {
        switch (text[1]) {
            case 'x': case 'X': return 16;
            case 'b': case 'B': return 2;
            case 'o': case 'O': return 8;
        }
    }
    return 10;
}

/* The parser decides whether the magnitude may include the signed minimum. */
uint64_t integer_magnitude(Source *source, Token token) {
    unsigned base = integer_base(token.text);
    const char *digits = token.text + (base == 10 ? 0 : 2);
    unsigned bits = source->compilation->narrow ? 32 : 64;
    uint64_t value = 0, limit = UINT64_C(1) << (bits - 1);
    if (!*digits) error_at(source, token.at, "invalid base-%u integer literal", base);
    for (const char *p = digits; *p; p++) {
        unsigned digit = *p >= '0' && *p <= '9' ? *p - '0' :
                         *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 :
                         *p >= 'A' && *p <= 'F' ? *p - 'A' + 10 : 16;
        if (digit >= base) error_at(source, token.at, "invalid base-%u integer literal", base);
        if (value > (limit - digit) / base) {
            error_at(source, token.at, "integer exceeds i%u range", bits);
        }
        value = value * base + digit;
    }
    return value;
}

static Token number_token(Source *source, const char *at, const char **cursor) {
    int kind = TK_INT;
    unsigned base = integer_base(at);
    const char *p = at;
    if (base != 10) {
        p += 2;
        while (identifier_start(*p) || isdigit((unsigned char)*p)) p++;
    } else {
        while (isdigit((unsigned char)*p)) p++;
        if (*p == '.' && isdigit((unsigned char)p[1])) {
            kind = TK_FLOAT;
            p++;
            while (isdigit((unsigned char)*p)) p++;
        }
        if (*p == 'e' || *p == 'E') {
            kind = TK_FLOAT;
            p++;
            if (*p == '-' || *p == '+') p++;
            if (!isdigit((unsigned char)*p)) error_at(source, at, "expected exponent digits");
            while (isdigit((unsigned char)*p)) p++;
        }
        if (identifier_start(*p)) error_at(source, at, "invalid numeric literal");
    }
    *cursor = p;
    return (Token){kind, at, copy_text(source, at, (size_t)(p - at))};
}

Token next_token(Source *source, const char **cursor) {
    const char *at = skip_space(source, *cursor);
    const char *p = at;
    int kind;
    if (!*p) {
        return (Token){TK_END, at, "end of file"};
    }
    if (*p == '"') {
        return string_token(source, at, cursor);
    }
    if (*p == '\'') return character_token(source, at, cursor);
    if (isdigit((unsigned char)*p)) return number_token(source, at, cursor);
    if (p[0] == '.' && p[1] == '.') {
        bool inclusive = p[2] == '=';
        *cursor = p + (inclusive ? 3 : 2);
        return inclusive ? (Token){TK_RANGE_INCLUSIVE, at, "..="} : (Token){TK_RANGE, at, ".."};
    }
    if (identifier_start(*p)) {
        do {
            p++;
        } while (identifier_start(*p) || isdigit((unsigned char)*p));
        kind = TK_NAME;
    } else {
        for (const Spelling *pair = pairs; pair->text; pair++) {
            if (strncmp(p, pair->text, 2) == 0) {
                *cursor = p + 2;
                return (Token){pair->kind, at, pair->text};
            }
        }
        if (!strchr("+-*/%(){}[];,:?.!=<>@&", *p)) {
            /* Input has already passed UTF-8 validation. Show a complete character. */
            int bytes = 1;
            while (((unsigned char)p[bytes] & 0xc0) == 0x80) bytes++;
            error_at(source, p, "unexpected character '%.*s'", bytes, p);
        }
        kind = *p++;
    }
    const char *text = copy_text(source, at, (size_t)(p - at));
    if (kind == TK_NAME) {
        for (const Spelling *word = keywords; word->text; word++) {
            if (strcmp(text, word->text) == 0) {
                kind = word->kind;
                break;
            }
        }
    }
    *cursor = p;
    return (Token){kind, at, text};
}
