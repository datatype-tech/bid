#ifndef BID_BITCODE_H
#define BID_BITCODE_H

#include <llvm-c/Core.h>
#include <stdbool.h>
#include <stdio.h>

bool write_bitcode(LLVMModuleRef module, FILE *stream);
bool link_bitcode(LLVMModuleRef module, const char *path);

#endif
