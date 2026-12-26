#ifndef BID_NATIVE_ABI_H
#define BID_NATIVE_ABI_H

#include <stdbool.h>

enum { NATIVE_MAX_ARGS = 32 };

bool native_symbol(const char *name);
bool native_signature(const char *signature, char *result, char params[NATIVE_MAX_ARGS + 1]);

#endif
