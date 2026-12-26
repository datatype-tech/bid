#include "bitcode.h"

#include <llvm-c/Analysis.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/IRReader.h>
#include <llvm-c/Linker.h>
#include <stdio.h>
#include <string.h>

static void diagnostic(LLVMDiagnosticInfoRef info, void *user) {
    char *description = LLVMGetDiagInfoDescription(info);
    fprintf(stderr, "bid: %s: %s\n", (const char *)user, description);
    LLVMDisposeMessage(description);
}

static bool compatible(LLVMModuleRef module, LLVMModuleRef input, const char *path) {
    const char *target = LLVMGetTarget(input);
    const char *layout = LLVMGetDataLayoutStr(input);
    if ((*target && strcmp(target, LLVMGetTarget(module))) ||
        (*layout && strcmp(layout, LLVMGetDataLayoutStr(module)))) {
        fprintf(stderr, "bid: bitcode target or layout mismatch in '%s', expected %s\n",
                path, LLVMGetTarget(module));
        return false;
    }
    /* Opaque pointers let the linker combine mismatched prototypes. Diagnose
       those calls before LLVM sees them as legal but incompatible casts. */
    for (LLVMValueRef fn = LLVMGetFirstFunction(input); fn; fn = LLVMGetNextFunction(fn)) {
        if (LLVMGetLinkage(fn) == LLVMInternalLinkage || LLVMGetLinkage(fn) == LLVMPrivateLinkage) continue;
        const char *name = LLVMGetValueName(fn);
        LLVMValueRef existing = LLVMGetNamedFunction(module, name);
        if (!strcmp(name, "main") || !strncmp(name, "bid.", 4) || !strncmp(name, "bid_", 4) ||
            LLVMGetNamedGlobal(module, name) ||
            (existing && (LLVMGlobalGetValueType(fn) != LLVMGlobalGetValueType(existing) ||
                          LLVMGetFunctionCallConv(fn) != LLVMGetFunctionCallConv(existing)))) {
            fprintf(stderr, "bid: incompatible or reserved bitcode symbol '%s' in '%s'\n", name, path);
            return false;
        }
    }
    for (LLVMValueRef g = LLVMGetFirstGlobal(input); g; g = LLVMGetNextGlobal(g)) {
        if (LLVMGetNamedFunction(module, LLVMGetValueName(g))) {
            fprintf(stderr, "bid: bitcode data conflicts with function '%s'\n", LLVMGetValueName(g));
            return false;
        }
    }
    return true;
}

bool link_bitcode(LLVMModuleRef module, const char *path) {
    LLVMContextRef context = LLVMGetModuleContext(module);
    LLVMMemoryBufferRef buffer;
    char *message = NULL;
    if (LLVMCreateMemoryBufferWithContentsOfFile(path, &buffer, &message)) {
        fprintf(stderr, "bid: cannot read '%s': %s\n", path, message);
        LLVMDisposeMessage(message);
        return false;
    }
    LLVMModuleRef input = NULL;
    LLVMDiagnosticHandler previous = LLVMContextGetDiagnosticHandler(context);
    void *user = LLVMContextGetDiagnosticContext(context);
    LLVMContextSetDiagnosticHandler(context, diagnostic, (void *)path);
    bool ok = false;
    /* LLVMParseIRInContext consumes the memory buffer even on failure. */
    if (LLVMParseIRInContext(context, buffer, &input, &message) ||
        LLVMVerifyModule(input, LLVMReturnStatusAction, &message)) {
        fprintf(stderr, "bid: invalid LLVM bitcode '%s': %s\n", path, message ? message : "");
    } else if (compatible(module, input, path)) {
        LLVMSetTarget(input, LLVMGetTarget(module));
        LLVMSetDataLayout(input, LLVMGetDataLayoutStr(module));
        ok = !LLVMLinkModules2(module, input);
        input = NULL; /* The linker consumed this module. */
    }
    LLVMDisposeMessage(message);
    if (input) LLVMDisposeModule(input);
    LLVMContextSetDiagnosticHandler(context, previous, user);
    return ok;
}

bool write_bitcode(LLVMModuleRef module, FILE *stream) {
    LLVMMemoryBufferRef buffer = LLVMWriteBitcodeToMemoryBuffer(module);
    size_t size = LLVMGetBufferSize(buffer);
    bool ok = fwrite(LLVMGetBufferStart(buffer), 1, size, stream) == size;
    LLVMDisposeMemoryBuffer(buffer);
    if (!ok) perror("bid: write bitcode");
    return ok;
}
