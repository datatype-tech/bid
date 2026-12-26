#ifndef BID_CODEGEN_H
#define BID_CODEGEN_H

#include "backend.h"

#include <llvm-c/Core.h>

/* The caller owns the module and must keep context alive for its lifetime. */
LLVMModuleRef generate_ir(Program *program, LLVMContextRef context, NativePart **parts);

#endif
