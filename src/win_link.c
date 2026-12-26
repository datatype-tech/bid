#include "win_link.h"

#include <llvm-c/Core.h>
#include <llvm-c/IRReader.h>
#include <llvm-c/TargetMachine.h>
#include <errno.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

typedef enum { TOOL_OK, TOOL_MISSING, TOOL_FAILED } ToolResult;

/* Tool lookup may fall back only if the executable is absent. Do not mask a
   real linker diagnostic by retrying with a different C or C++ runtime. */
static ToolResult invoke(char **args) {
    pid_t pid;
    int error = posix_spawnp(&pid, args[0], NULL, NULL, args, environ);
    if (error == ENOENT) return TOOL_MISSING;
    if (error) {
        fprintf(stderr, "bid: cannot run '%s': %s\n", args[0], strerror(error));
        return TOOL_FAILED;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror(args[0]);
        return TOOL_FAILED;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return TOOL_OK;
    fprintf(stderr, "bid: Windows x64 link failed using %s\n", args[0]);
    return TOOL_FAILED;
}

static bool valid_input(FILE *file, const char *ext) {
    unsigned char head[64];
    size_t n = fread(head, 1, sizeof(head), file);
    if (!strcasecmp(ext, ".lib") || !strcasecmp(ext, ".a")) {
        /* The linker validates the selected archive members. */
        return n >= 8 && !memcmp(head, "!<arch>\n", 8);
    }
    if (!strcasecmp(ext, ".obj") || !strcasecmp(ext, ".o")) {
        return n >= 20 && (!memcmp(head, "\x64\x86", 2) ||
               (!memcmp(head, "\0\0\xff\xff", 4) && !memcmp(head + 6, "\x64\x86", 2)));
    }
    if (strcasecmp(ext, ".dll") || n != sizeof(head) || memcmp(head, "MZ", 2)) return false;
    uint32_t offset = (uint32_t)head[60] | (uint32_t)head[61] << 8 |
                      (uint32_t)head[62] << 16 | (uint32_t)head[63] << 24;
    return !fseeko(file, offset, SEEK_SET) && fread(head, 1, 24, file) == 24 &&
           !memcmp(head, "PE\0\0\x64\x86", 6) && (head[23] & 0x20); /* IMAGE_FILE_DLL */
}

/* Use the same LLVM x64 target as the Bid object. The system CRT supplies the
   output primitives. _write takes a byte count, not a format string. */
static const char errors_ir[] =
    "declare i64 @strlen(ptr)\n"
    "declare i32 @_write(i32, ptr, i32)\n"
    "define void @bid_win_error(ptr %msg) {\n"
    "    %size = call i64 @strlen(ptr %msg)\n"
    "    %count = trunc i64 %size to i32\n"
    "    call i32 @_write(i32 2, ptr %msg, i32 %count)\n"
    "    ret void\n"
    "}\n";

/* Minimal startup for the GNU PE linker without MinGW. It is suitable for
   plain functions, not libraries that require C++ CRT initialization. */
static const char start_ir[] =
    "@_fltused = global i32 0\n"
    "declare i32 @main()\n"
    "declare void @exit(i32) noreturn\n"
    "define void @bid_windows_start() noreturn {\n"
    "    %code = call i32 @main()\n"
    "    call void @exit(i32 %code)\n"
    "    unreachable\n"
    "}\n"
    "define void @__main() { ret void }\n";

static bool emit_support(const char *ir, char *path) {
    const char *triple = "x86_64-w64-windows-gnu";
    LLVMTargetRef target;
    LLVMTargetMachineRef machine = NULL;
    LLVMContextRef context = LLVMContextCreate();
    LLVMModuleRef module = NULL;
    char *message = NULL;
    LLVMMemoryBufferRef buffer = LLVMCreateMemoryBufferWithMemoryRangeCopy(ir, strlen(ir), "bid.win");
    /* LLVMParseIRInContext consumes the memory buffer. */
    bool ok = !LLVMParseIRInContext(context, buffer, &module, &message) &&
              !LLVMGetTargetFromTriple(triple, &target, &message);
    if (ok) {
        machine = LLVMCreateTargetMachine(target, triple, "generic", "", LLVMCodeGenLevelDefault,
                                          LLVMRelocPIC, LLVMCodeModelDefault);
        LLVMSetTarget(module, triple);
        ok = machine && !LLVMTargetMachineEmitToFile(machine, module, path, LLVMObjectFile, &message);
    }
    if (!ok) fprintf(stderr, "bid: Windows startup: %s\n", message ? message : "no x64 target");
    LLVMDisposeMessage(message);
    if (machine) LLVMDisposeTargetMachine(machine);
    if (module) LLVMDisposeModule(module);
    LLVMContextDispose(context);
    return ok;
}

static bool write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        return false;
    }
    bool ok = fputs(text, file) >= 0;
    if (fclose(file) || !ok) {
        perror(path);
        return false;
    }
    return true;
}

static bool make_crt(char *def, char *lib, char *guard) {
    /* Refuse linked members that rely on startup work this fallback cannot
       do. DLLs run their own initialization through the Windows loader. */
    static const char check_sections[] =
        "SECTIONS { .bidcrt : { *(.ctor .ctors .ctors.* .dtor .dtors .dtors.*\n"
        "    .CRT .CRT$* .tls .tls$*) } } INSERT BEFORE .text;\n"
        "ASSERT(SIZEOF(.bidcrt) == 0, \"bid: Windows static initialization or TLS needs MinGW-w64\")\n";
    if (!write_text(guard, check_sections)) return false;
    if (!write_text(def, "LIBRARY msvcrt.dll\nEXPORTS\nexit\n_write\nstrlen\nstrcmp\n"
                         "memcpy\nmemmove\nmemset\nmemcmp\nprintf\nputchar\nputs\n")) return false;
    char *args[] = {"llvm-dlltool-18", "-m", "i386:x86-64", "-d", def, "-l", lib, NULL};
    ToolResult result = invoke(args);
    if (result == TOOL_MISSING) {
        args[0] = "llvm-dlltool";
        result = invoke(args);
    }
    if (result == TOOL_MISSING) {
        fputs("bid: Windows x64 linking needs MinGW-w64 or llvm-dlltool and GNU PE ld\n", stderr);
    }
    return result == TOOL_OK;
}

bool win_link(Source *source, const char *dir, const char *object, const char *output,
              const char *const *inputs, size_t count) {
    char **args = allocate(source, (count + 16) * sizeof(*args));
    size_t n = 1;
    args[n++] = "-o";
    args[n++] = (char *)output;
    args[n++] = (char *)object;
    for (size_t i = 0; i < count; i++) {
        const char *path = inputs[i];
        const char *ext = strrchr(path, '.');
        FILE *file = fopen(path, "rb");
        if (!file) {
            perror(path);
            return false;
        }
        bool valid = ext && valid_input(file, ext);
        fclose(file);
        if (!valid) {
            fprintf(stderr, "bid: expected Windows x64 .obj, .o, .a, .lib or .dll: %s\n", path);
            return false;
        }
        args[n++] = path[0] == '/' ? (char *)path : join(source, "./", path);
    }

    char *errors = join(source, dir, "/errors.obj");
    char *startup = join(source, dir, "/start.obj");
    char *def = join(source, dir, "/msvcrt.def");
    char *crt = join(source, dir, "/msvcrt.lib");
    char *guard = join(source, dir, "/check.ld");
    ToolResult result = TOOL_FAILED;
    if (!emit_support(errors_ir, errors)) goto cleanup;
    args[n++] = errors;
    args[n] = NULL;
    args[0] = "x86_64-w64-mingw32-g++";
    result = invoke(args);
    if (result == TOOL_MISSING) {
        args[0] = "x86_64-w64-mingw32-gcc";
        result = invoke(args);
    }
    if (result == TOOL_MISSING && make_crt(def, crt, guard) && emit_support(start_ir, startup)) {
        args[0] = "ld";
        args[n++] = "-mi386pep";
        args[n++] = "--subsystem=console";
        args[n++] = "--entry=bid_windows_start";
        args[n++] = startup;
        args[n++] = crt;
        args[n++] = "-T";
        args[n++] = guard;
        args[n] = NULL;
        result = invoke(args);
        if (result == TOOL_MISSING) fputs("bid: GNU PE linker 'ld' not found\n", stderr);
    }
cleanup:
    unlink(guard);
    unlink(crt);
    unlink(def);
    unlink(startup);
    unlink(errors);
    return result == TOOL_OK;
}
