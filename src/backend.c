#include "backend.h"
#include "cache.h"
#include "bitcode.h"
#include "codegen.h"

#include <llvm-c/Analysis.h>
#include <llvm-c/ExecutionEngine.h>
#include <llvm-c/Transforms/PassBuilder.h>
#include <stdlib.h>
#include <string.h>

static bool verify(LLVMModuleRef module) {
    char *message = NULL;
    bool failed = LLVMVerifyModule(module, LLVMReturnStatusAction, &message);
    if (failed) {
        fprintf(stderr, "bid: LLVM verification failed: %s\n", message);
    }
    LLVMDisposeMessage(message);
    return !failed;
}

static void attribute(Backend *backend, LLVMValueRef fn, const char *name, bool enabled) {
    unsigned id = LLVMGetEnumAttributeKindForName(name, strlen(name));
    if (enabled) {
        LLVMAttributeRef attr = LLVMCreateEnumAttribute(backend->context, id, 0);
        LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex, attr);
    } else {
        LLVMRemoveEnumAttributeAtIndex(fn, LLVMAttributeFunctionIndex, id);
    }
}

static bool has_attribute(LLVMValueRef fn, const char *name) {
    unsigned id = LLVMGetEnumAttributeKindForName(name, strlen(name));
    return LLVMGetEnumAttributeAtIndex(fn, LLVMAttributeFunctionIndex, id) != NULL;
}

static const char pause_key[] = "bid.paused";
enum { PAUSE_KEY_SIZE = sizeof(pause_key) - 1 };

/* Preserve both Bid hints and attributes from linked bitcode. LLVM requires
   noinline with optnone, but rejects alwaysinline, optsize and minsize. Keep
   the original state on the function itself: a module pass may delete it. */
static void pause_optimization(Backend *backend, LLVMValueRef fn, bool pause) {
    static const char *const names[] = {"noinline", "alwaysinline", "optsize", "minsize"};
    enum { COUNT = sizeof(names) / sizeof(names[0]) };
    LLVMAttributeRef saved = LLVMGetStringAttributeAtIndex(fn, LLVMAttributeFunctionIndex, pause_key,
                                                          PAUSE_KEY_SIZE);
    if (pause) {
        if (saved || has_attribute(fn, "optnone")) return;
        char flags[COUNT];
        for (unsigned i = 0; i < COUNT; i++) {
            flags[i] = has_attribute(fn, names[i]) ? '1' : '0';
            attribute(backend, fn, names[i], i == 0);
        }
        attribute(backend, fn, "optnone", true);
        saved = LLVMCreateStringAttribute(backend->context, pause_key, PAUSE_KEY_SIZE, flags, COUNT);
        LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex, saved);
    } else if (saved) {
        unsigned size;
        const char *flags = LLVMGetStringAttributeValue(saved, &size);
        if (size != COUNT) return;
        attribute(backend, fn, "optnone", false);
        for (unsigned i = 0; i < COUNT; i++) {
            attribute(backend, fn, names[i], flags[i] == '1');
        }
        LLVMRemoveStringAttributeAtIndex(fn, LLVMAttributeFunctionIndex, pause_key, PAUSE_KEY_SIZE);
    }
}

static char requested_level(LLVMValueRef fn) {
    LLVMAttributeRef level = LLVMGetStringAttributeAtIndex(fn, LLVMAttributeFunctionIndex, "bid.opt", 7);
    if (!level) return 0;
    unsigned length;
    const char *value = LLVMGetStringAttributeValue(level, &length);
    return length == 1 ? value[0] : 0;
}

static bool run_passes(Backend *backend, const char *pipeline) {
    LLVMPassBuilderOptionsRef options = LLVMCreatePassBuilderOptions();
    LLVMErrorRef error = LLVMRunPasses(backend->module, pipeline, backend->machine, options);
    LLVMDisposePassBuilderOptions(options);
    if (error) {
        char *message = LLVMGetErrorMessage(error);
        fprintf(stderr, "bid: LLVM optimization: %s\n", message);
        LLVMDisposeErrorMessage(message);
        return false;
    }
    return verify(backend->module);
}

/* LLVM 18's C pass manager operates on modules. Run function-only passes for
   explicit overrides and exclude the other functions with temporary optnone.
   The normal module pipeline runs once, last, for the command-line level. */
static bool optimize(Backend *backend, char global) {
    static const struct {
        char level;
        const char *passes;
    } groups[] = {
        {'1', "function(sroa,early-cse,simplifycfg,instcombine)"},
        {'2', "function(sroa,early-cse,instcombine,simplifycfg,reassociate,gvn,dse,instcombine)"},
        {'3', "function(sroa,early-cse,instcombine,simplifycfg,reassociate,gvn,loop-unroll,slp-vectorizer,dse,instcombine,simplifycfg)"},
        {'s', "function(sroa,early-cse,instcombine,simplifycfg,gvn,dse,simplifycfg)"},
        {'z', "function(sroa,early-cse,instcombine,simplifycfg,adce,simplifycfg)"}
    };
    bool used[256] = {false};
    LLVMModuleRef module = backend->module;
    bool overrides = false;
    for (LLVMValueRef fn = LLVMGetFirstFunction(module); fn; fn = LLVMGetNextFunction(fn)) {
        if (LLVMGetStringAttributeAtIndex(fn, LLVMAttributeFunctionIndex, pause_key, PAUSE_KEY_SIZE)) {
            fprintf(stderr, "bid: reserved attribute '%s' on '%s'\n", pause_key, LLVMGetValueName(fn));
            return false;
        }
        char level = requested_level(fn);
        if (!level) continue;
        used[(unsigned char)level] = true;
        overrides = true;
    }
    size_t count = sizeof(groups) / sizeof(groups[0]);
    char defaults[16];
    snprintf(defaults, sizeof(defaults), "default<O%c>", global);
    if (!overrides) return global == '0' || run_passes(backend, defaults);
    for (size_t i = 0; i <= count; i++) {
        char level = i == count ? global : groups[i].level;
        if (i < count && (level == global || !used[(unsigned char)level])) continue;
        for (LLVMValueRef fn = LLVMGetFirstFunction(module); fn; fn = LLVMGetNextFunction(fn)) {
            if (LLVMIsDeclaration(fn)) continue;
            char requested = requested_level(fn);
            bool off = level != '0' && (requested ? requested : global) != level;
            pause_optimization(backend, fn, off);
        }
        if (level != '0' && !run_passes(backend, i == count ? defaults : groups[i].passes)) return false;
    }
    for (LLVMValueRef fn = LLVMGetFirstFunction(module); fn; fn = LLVMGetNextFunction(fn)) {
        pause_optimization(backend, fn, false);
    }
    return verify(module);
}

bool backend_compile(Backend *backend, Program *program, char optimization) {
    if (LLVMInitializeNativeTarget() || LLVMInitializeNativeAsmPrinter()) {
        fputs("bid: LLVM native target unavailable\n", stderr);
        return false;
    }
    /* The native backend was registered above. Skip other backends when
       using a distribution of LLVM built for a subset of targets. */
#ifdef BID_LLVM_WEBASSEMBLY
    if (backend->target == TARGET_WASM32) {
        LLVMInitializeWebAssemblyTargetInfo();
        LLVMInitializeWebAssemblyTarget();
        LLVMInitializeWebAssemblyTargetMC();
        LLVMInitializeWebAssemblyAsmPrinter();
    }
#endif
#ifdef BID_LLVM_AARCH64
    if (backend->target == TARGET_MACOS_ARM64 || backend->target == TARGET_LINUX_ARM64) {
        LLVMInitializeAArch64TargetInfo();
        LLVMInitializeAArch64Target();
        LLVMInitializeAArch64TargetMC();
        LLVMInitializeAArch64AsmPrinter();
    }
#endif
#ifdef BID_LLVM_X86
    if (backend->target == TARGET_WINDOWS_X64 || backend->target == TARGET_MACOS_X64 ||
        backend->target == TARGET_LINUX_X64) {
        LLVMInitializeX86TargetInfo();
        LLVMInitializeX86Target();
        LLVMInitializeX86TargetMC();
        LLVMInitializeX86AsmPrinter();
    }
#endif
    const char *selected = target_triple(backend->target);
    char *triple = selected ? LLVMCreateMessage(selected) : LLVMGetDefaultTargetTriple();
    LLVMTargetRef target;
    char *message = NULL;
    if (LLVMGetTargetFromTriple(triple, &target, &message)) {
        fprintf(stderr, "bid: %s\n", message);
        LLVMDisposeMessage(message);
        LLVMDisposeMessage(triple);
        return false;
    }
    unsigned level = optimization == 's' || optimization == 'z' ? 2u : (unsigned)(optimization - '0');
    backend->opt_level = level;
    backend->machine = LLVMCreateTargetMachine(target, triple, "generic", "",
                                               (LLVMCodeGenOptLevel)level,
                                               backend->target == TARGET_WASM32 ? LLVMRelocStatic : LLVMRelocPIC,
                                               LLVMCodeModelDefault);
    if (!backend->machine) {
        fprintf(stderr, "bid: cannot create target machine for %s\n", triple);
        LLVMDisposeMessage(triple);
        return false;
    }
    if (backend->module) {
        LLVMDisposeMessage(triple);
        return verify(backend->module);
    }
    backend->context = LLVMContextCreate();
    backend->module = generate_ir(program, backend->context, backend->incremental ? &backend->parts : NULL);
    if (!backend->module) {
        LLVMDisposeMessage(triple);
        fputs("bid: cannot link imported LLVM modules\n", stderr);
        return false;
    }
    LLVMSetTarget(backend->module, triple);
    LLVMTargetDataRef layout = LLVMCreateTargetDataLayout(backend->machine);
    LLVMSetModuleDataLayout(backend->module, layout);
    for (NativePart *p = backend->parts; p; p = p->next) {
        if (!p->ir) continue;
        LLVMSetTarget(p->ir, triple);
        LLVMSetModuleDataLayout(p->ir, layout);
    }
    LLVMDisposeTargetData(layout);
    LLVMDisposeMessage(triple);
    for (NativePart *p = backend->parts; p; p = p->next) {
        if (p->bytes) continue;
        Backend part = *backend;
        part.module = p->ir;
        if (!verify(part.module) || !optimize(&part, optimization)) return false;
        if (LLVMTargetMachineEmitToMemoryBuffer(backend->machine, p->ir, LLVMObjectFile,
                                                &message, &p->bytes)) {
            fprintf(stderr, "bid: object generation for %s: %s\n", p->owner->name, message);
            LLVMDisposeMessage(message);
            return false;
        }
        cache_write_part(program, p->owner, p->bytes);
        LLVMDisposeModule(p->ir);
        p->ir = NULL;
    }
    for (size_t i = 0; i < backend->bitcode_count; i++) {
        if (!link_bitcode(backend->module, backend->bitcode[i])) return false;
    }
    if (!verify(backend->module)) return false;
    return optimize(backend, optimization);
}

bool backend_write(Backend *backend, FILE *stream, bool object, Cache *cache) {
    bool ok;
    if (object) {
        char *message = NULL;
        LLVMMemoryBufferRef buffer;
        if (LLVMTargetMachineEmitToMemoryBuffer(backend->machine, backend->module, LLVMObjectFile,
                                                &message, &buffer)) {
            fprintf(stderr, "bid: object generation: %s\n", message);
            LLVMDisposeMessage(message);
            return false;
        }
        size_t size = LLVMGetBufferSize(buffer);
        ok = fwrite(LLVMGetBufferStart(buffer), 1, size, stream) == size;
        if (ok && cache) cache_save_object(cache, LLVMGetBufferStart(buffer), size);
        LLVMDisposeMemoryBuffer(buffer);
    } else {
        char *ir = LLVMPrintModuleToString(backend->module);
        ok = fputs(ir, stream) != EOF;
        LLVMDisposeMessage(ir);
    }
    if (!ok || fflush(stream) == EOF) {
        perror("bid: write output");
        return false;
    }
    return true;
}

int backend_run(Backend *backend, const char *path, int argc, char **argv) {
    LLVMLinkInMCJIT();
    struct LLVMMCJITCompilerOptions options;
    LLVMInitializeMCJITCompilerOptions(&options, sizeof(options));
    options.OptLevel = backend->opt_level;
    LLVMExecutionEngineRef engine;
    char *message = NULL;
    LLVMValueRef entry = LLVMGetNamedFunction(backend->module, "main");
    /* The MCJIT constructor takes ownership of the module. */
    LLVMModuleRef module = backend->module;
    backend->module = NULL;
    if (LLVMCreateMCJITCompilerForModule(&engine, module, &options, sizeof(options), &message)) {
        fprintf(stderr, "bid: LLVM JIT: %s\n", message);
        LLVMDisposeMessage(message);
        return 1;
    }
    const char **args = calloc((size_t)argc + 2, sizeof(*args));
    if (!args) {
        LLVMDisposeExecutionEngine(engine);
        perror("bid: program arguments");
        return 1;
    }
    args[0] = path;
    for (int i = 0; i < argc; i++) args[i + 1] = argv[i];
    int result = LLVMRunFunctionAsMain(engine, entry, (unsigned)argc + 1, args, NULL);
    free(args);
    LLVMDisposeExecutionEngine(engine);
    return result;
}

void backend_dispose(Backend *backend) {
    for (NativePart *p = backend->parts; p; p = p->next) {
        if (p->ir) LLVMDisposeModule(p->ir);
        if (p->bytes) LLVMDisposeMemoryBuffer(p->bytes);
    }
    if (backend->module) LLVMDisposeModule(backend->module);
    if (backend->machine) LLVMDisposeTargetMachine(backend->machine);
    if (backend->context) LLVMContextDispose(backend->context);
}
