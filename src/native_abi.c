#include "native_abi.h"

#include <string.h>

static bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool native_symbol(const char *name) {
    /* Never let user declarations change the types of generated calls. */
    static const char *const reserved[] = {
        "main", "printf", "dprintf", "exit", "abort", "strcmp", "strlen", "_start",
        "puts", "putchar", "memcmp", "_write", "_fltused",
        "memset", "memcpy", "memmove", "malloc", "free", "calloc", "realloc"
    };
    if (!letter(*name) || !strncmp(name, "bid_", 4) || !strncmp(name, "__", 2)) return false;
    for (const char *p = name + 1; *p; p++) {
        if (!letter(*p) && (*p < '0' || *p > '9')) return false;
    }
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++) {
        if (!strcmp(name, reserved[i])) return false;
    }
    return true;
}

static char read_type(const char **p) {
    static const struct {
        const char *name;
        char code;
    } types[] = {{"i32", 'i'}, {"i64", 'I'}, {"f64", 'd'}, {"str", 's'}, {"void", 'v'}};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        size_t n = strlen(types[i].name);
        if (!strncmp(*p, types[i].name, n)) {
            *p += n;
            return types[i].code;
        }
    }
    return 0;
}

bool native_signature(const char *signature, char *result, char params[NATIVE_MAX_ARGS + 1]) {
    const char *p = signature;
    *result = read_type(&p);
    if (!*result || *result == 's' || *p++ != '(') return false;
    unsigned count = 0;
    if (*p != ')') {
        for (;;) {
            char code = read_type(&p);
            if (!code || code == 'v' || count == NATIVE_MAX_ARGS) return false;
            params[count++] = code;
            if (*p != ',') break;
            p++;
        }
    }
    params[count] = 0;
    return *p == ')' && !p[1];
}
