#include "cross_link.h"
#include "link_tool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool run_lld(Source *source, char **args, char *name) {
    args[0] = join(source, name, "-18");
    ToolResult result = invoke_tool(args);
    if (result == TOOL_MISSING) {
        args[0] = join(source, BID_LLVM_PREFIX "/bin/", name);
        result = invoke_tool(args);
    }
    if (result == TOOL_MISSING) {
        args[0] = name;
        result = invoke_tool(args);
    }
    if (result == TOOL_MISSING) fprintf(stderr, "bid: install LLD 18 to provide %s\n", name);
    return result == TOOL_OK;
}

/* Only describe symbols that Bid itself emits. These are imports from the
   target system at run time. An SDK is needed for additional Apple APIs. */
static bool write_system_stub(const char *path) {
    static const char stub[] =
        "--- !tapi-tbd\n"
        "tbd-version: 4\n"
        "targets: [ x86_64-macos, arm64-macos ]\n"
        "install-name: '/usr/lib/libSystem.B.dylib'\n"
        "exports:\n"
        "  - targets: [ x86_64-macos, arm64-macos ]\n"
        "    symbols: [ dyld_stub_binder, _printf, _dprintf, _exit, _puts, _putchar,\n"
        "               _strcmp, _strlen, _memcmp, _memcpy, _memset, _memmove,\n"
        "               ___bzero, ____chkstk_darwin ]\n"
        "...\n";
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        return false;
    }
    bool ok = fputs(stub, file) >= 0;
    if (fclose(file) || !ok) {
        perror(path);
        return false;
    }
    return true;
}

static bool link_macos(Source *source, const char *dir, char *output, const Options *options,
                       char **args, size_t n) {
    args[n++] = "-arch";
    args[n++] = options->target == TARGET_MACOS_ARM64 ? "arm64" : "x86_64";
    args[n++] = "-platform_version";
    args[n++] = "macos";
    args[n++] = "11.0";
    args[n++] = "11.0";
    args[n++] = "-adhoc_codesign";
    args[n++] = "-fatal_warnings";
    args[n++] = "-rpath";
    args[n++] = "@loader_path";
    if (options->shared) {
        args[n++] = "-dylib";
        args[n++] = "-install_name";
        args[n++] = join(source, "@rpath", strrchr(output, '/'));
    }
    const char *sdk = getenv("BID_MACOS_SDK");
    char *stub = NULL;
    if (sdk && *sdk) {
        args[n++] = "-syslibroot";
        args[n++] = (char *)sdk;
        args[n++] = "-lSystem";
    } else {
        stub = join(source, dir, "/libSystem.tbd");
        if (!write_system_stub(stub)) {
            unlink(stub);
            return false;
        }
        args[n++] = stub;
    }
    args[n] = NULL;
    bool ok = run_lld(source, args, "ld64.lld");
    if (stub) unlink(stub);
    return ok;
}

static bool link_wasm(Source *source, const Options *options, char **args, size_t n) {
    args[n++] = "--fatal-warnings";
    args[n++] = "--stack-first";
    args[n++] = "-z";
    args[n++] = "stack-size=1048576";
    if (options->shared) {
        /* The wasm-export-name attributes retain only explicit exports. */
        args[n++] = "--no-entry";
    } else {
        const char *lib = getenv("BID_WASI_LIBDIR");
        if (!lib || !*lib) lib = "/usr/lib/wasm32-wasi";
        char *builtins = getenv("BID_WASI_BUILTINS");
        if (!builtins || !*builtins) {
            builtins = BID_LLVM_PREFIX "/lib/clang/18/lib/wasi/libclang_rt.builtins-wasm32.a";
        }
        char *crt = join(source, lib, "/crt1-command.o");
        char *libc = join(source, lib, "/libc.a");
        if (access(crt, R_OK) || access(libc, R_OK) || access(builtins, R_OK)) {
            fputs("bid: WASI commands require wasi-libc and libclang-rt-18-dev-wasm32 "
                  "(BID_WASI_LIBDIR and BID_WASI_BUILTINS)\n", stderr);
            return false;
        }
        args[n++] = crt;
        args[n++] = libc;
        args[n++] = builtins;
    }
    args[n] = NULL;
    return run_lld(source, args, "wasm-ld");
}

/* LLD can resolve imports against a thin dylib of the wrong architecture.
   Validate the thin Mach-O header before linking. LLD selects the slice in
   a universal binary and validates archive members and text stubs. */
static bool mac_binary(const char *path, TargetPlatform target, bool library) {
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    unsigned char header[32];
    size_t n = fread(header, 1, sizeof(header), file);
    fclose(file);
    if (n < 8) return false;
    if (!memcmp(header, "\xca\xfe\xba\xbe", 4) || !memcmp(header, "\xca\xfe\xba\xbf", 4)) return true;
    const char *cpu = target == TARGET_MACOS_ARM64 ? "\x0c\0\0\1" : "\x07\0\0\1";
    const char *type = library ? "\x06\0\0\0" : "\x01\0\0\0";
    return n == sizeof(header) && !memcmp(header, "\xcf\xfa\xed\xfe", 4) &&
           !memcmp(header + 4, cpu, 4) && !memcmp(header + 12, type, 4);
}

bool cross_link(Source *source, const char *dir, char *object, char *output, const Options *options) {
    char **args = allocate(source, (options->link_count + 24) * sizeof(*args));
    size_t n = 1;
    args[n++] = "-o";
    args[n++] = output;
    args[n++] = object;
    bool wasm = options->target == TARGET_WASM32;
    for (size_t i = 0; i < options->link_count; i++) {
        const char *path = options->links[i];
        const char *ext = strrchr(path, '.');
        if (!ext || (strcmp(ext, ".o") && strcmp(ext, ".a") &&
                     (wasm || (strcmp(ext, ".dylib") && strcmp(ext, ".tbd"))))) {
            fprintf(stderr, "bid: unsupported %s link input '%s'\n", wasm ? "Wasm" : "macOS", path);
            return false;
        }
        if (!wasm && (!strcmp(ext, ".dylib") || !strcmp(ext, ".o")) &&
            !mac_binary(path, options->target, !strcmp(ext, ".dylib"))) {
            fprintf(stderr, "bid: expected matching macOS architecture and file type for '%s'\n", path);
            return false;
        }
        args[n++] = path[0] == '/' ? (char *)path : join(source, "./", path);
    }
    if (wasm) return link_wasm(source, options, args, n);
    return link_macos(source, dir, output, options, args, n);
}
