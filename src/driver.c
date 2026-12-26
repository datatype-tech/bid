#include "cli.h"
#include "backend.h"
#include "bitcode.h"
#include "cache.h"
#include "linux_link.h"
#include "cross_link.h"
#include "win_link.h"

#include <llvm-c/Core.h>
#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static const char *entry_path(Source *source, const char *directory) {
    size_t n = strlen(directory);
    return join(source, directory, n && directory[n - 1] == '/' ? "main.bid" : "/main.bid");
}

static int init_project(Source *source, const Options *options) {
    const char *dir = options->input;
    if (!*dir || (mkdir(dir, 0777) && errno != EEXIST)) {
        fprintf(stderr, "bid: cannot create directory '%s'\n", dir);
        return 1;
    }
    const char *path = entry_path(source, dir);
    FILE *file = fopen(path, "wx");
    if (!file) {
        fprintf(stderr, "bid: cannot create '%s': %s\n", path, strerror(errno));
        return 1;
    }
    const char *template =
        "var main() => {\n"
        "    var const name = \"Bid\";\n"
        "    print(\"Hello, {str}!\\n\", name);\n"
        "}\n";
    bool ok = fputs(template, file) != EOF;
    if (fclose(file) || !ok) {
        perror(path);
        unlink(path);
        return 1;
    }
    if (!options->quiet) {
        fprintf(stderr, "已创建 %s\n", path);
        if (!strcmp(dir, ".")) {
            fputs("运行  bid run\n", stderr);
        } else {
            fprintf(stderr, "运行  bid run \"%s\"\n", dir);
        }
    }
    return 0;
}

static const char *default_output(Source *source, const Options *options) {
    bool use_stdin = !strcmp(options->input, "-");
    const char *path = use_stdin ? "main" : source->path;
    size_t n = strlen(path);
    bool bid = n > 4 && !strcmp(path + n - 4, ".bid") && path[n - 5] != '/';
    const char *stem = bid ? copy_text(source, path, n - 4) : path;
    if (options->command == CMD_BC) return join(source, stem, ".bc");
    bool windows = options->target == TARGET_WINDOWS_X64;
    if (options->command == CMD_OBJ) return join(source, stem, windows ? ".obj" : ".o");
    if (options->target == TARGET_WASM32) return join(source, stem, ".wasm");
    if (options->shared) {
        return join(source, stem, windows ? ".dll" : target_macos(options->target) ? ".dylib" : ".so");
    }
    if (windows) return join(source, stem, ".exe");
    if (use_stdin) return "a.out";
    return bid ? stem : join(source, path, ".out");
}

static const char *link_input(const Options *options, size_t i) {
    return i < options->link_count ? options->links[i] : options->bitcode[i - options->link_count];
}

static bool safe_output(Module *modules, const Options *options, const char *output) {
    struct stat src, dest;
    if (lstat(output, &dest)) {
        if (errno == ENOENT) return true;
        perror(output);
        return false;
    }
    if (!S_ISREG(dest.st_mode)) {
        fprintf(stderr, "bid: output must be a regular file: %s\n", output);
        return false;
    }
    for (size_t i = 0; i < options->link_count + options->bitcode_count; i++) {
        if (!stat(link_input(options, i), &src) && src.st_dev == dest.st_dev && src.st_ino == dest.st_ino) {
            fprintf(stderr, "bid: refusing to overwrite link input '%s'\n", output);
            return false;
        }
    }
    for (Module *module = modules; module; module = module->next) {
        if (!stat(module->source->path, &src) && src.st_dev == dest.st_dev && src.st_ino == dest.st_ino) {
            fprintf(stderr, "bid: refusing to overwrite source file '%s'\n", output);
            return false;
        }
    }
    for (Package *p = modules->package->project; p; p = p->next) {
        if (p->manifest && !stat(p->manifest->path, &src) &&
            src.st_dev == dest.st_dev && src.st_ino == dest.st_ino) {
            fprintf(stderr, "bid: refusing to overwrite package manifest '%s'\n", output);
            return false;
        }
    }
    return true;
}

typedef struct {
    Cache *cache;
    Backend *backend;
    char *object;
    size_t size;
} Artifact;

static int write_artifact(Source *source, Module *modules, const Options *options, Artifact *artifact) {
    Command cmd = options->command;
    const char *output = options->output;
    if (cmd == CMD_IR && (!output || !strcmp(output, "-"))) {
        return backend_write(artifact->backend, stdout, false, NULL) ? 0 : 1;
    }
    if (!output) output = default_output(source, options);
    if (!safe_output(modules, options, output)) return 1;

    /* Only replace an existing product after both emission and linking succeed. */
    const char *full = output[0] == '/' ? output : join(source, "./", output);
    const char *slash = strrchr(full, '/');
    const char *parent = copy_text(source, full, (size_t)(slash - full + 1));
    char *dir = join(source, parent, ".bid-XXXXXX");
    if (!mkdtemp(dir)) {
        fprintf(stderr, "bid: cannot write '%s': %s\n", output, strerror(errno));
        return 1;
    }
    const char *name = cmd == CMD_IR ? "/module.ll" : cmd == CMD_BC ? "/module.bc" : "/module.o";
    char *intermediate = join(source, dir, name);
    /* PE records the DLL basename in its export table. Isolate the final
       filename from staging inputs even when the user calls it module.o. */
    char *products = join(source, dir, "/out");
    const char *product = options->shared ? slash :
                          options->target == TARGET_WINDOWS_X64 ? "/program.exe" : "/program";
    char *executable = join(source, products, product);
    if (cmd == CMD_BUILD && mkdir(products, 0700)) {
        perror(products);
        rmdir(dir);
        return 1;
    }
    FILE *file = fopen(intermediate, "wb");
    bool ok = false;
    if (!file) {
        perror(intermediate);
    } else {
        if (cmd == CMD_BC) {
            ok = write_bitcode(artifact->backend->module, file);
        } else if (artifact->object) {
            ok = fwrite(artifact->object, 1, artifact->size, file) == artifact->size;
            if (!ok) perror(intermediate);
        } else {
            ok = backend_write(artifact->backend, file, cmd != CMD_IR, artifact->cache);
        }
        if (fclose(file)) {
            perror(intermediate);
            ok = false;
        }
    }
    if (ok && cmd == CMD_BUILD && options->target == TARGET_WINDOWS_X64) {
        ok = win_link(source, dir, intermediate, executable, options->links, options->link_count);
    } else if (ok && cmd == CMD_BUILD &&
               (target_macos(options->target) || options->target == TARGET_WASM32)) {
        ok = cross_link(source, dir, intermediate, executable, options);
    } else if (ok && cmd == CMD_BUILD) {
        char *runtime = join(source, dir, "/libbidrt.a");
        NativePart *parts = artifact->backend->parts;
        ok = linux_link(source, parts, dir, intermediate, executable, runtime, options);
        for (NativePart *p = parts; p; p = p->next) {
            if (p->path) unlink(p->path);
        }
        unlink(runtime);
    }
    if (ok && rename(cmd == CMD_BUILD ? executable : intermediate, output)) {
        perror(output);
        ok = false;
    }
    unlink(intermediate);
    unlink(executable);
    rmdir(products);
    rmdir(dir);
    if (ok && !options->quiet) fprintf(stderr, "已生成 %s\n", output);
    return ok ? 0 : 1;
}

/* A native run takes the same linker path as build. MCJIT must never try
   to jump to an unresolved address, including on a cached bitcode hit. */
static int run_linked(Source *source, Module *modules, const Options *options, Artifact *artifact) {
    char dir[] = "/tmp/bid-run-XXXXXX";
    if (!mkdtemp(dir)) {
        perror("bid: temporary executable");
        return 1;
    }
    char *output = join(source, dir, "/app");
    Options build = *options;
    build.command = CMD_BUILD;
    build.output = output;
    build.quiet = true;
    int result = write_artifact(source, modules, &build, artifact);
    if (!result) {
        char **args = allocate(source, ((size_t)options->argc + 2) * sizeof(*args));
        args[0] = (char *)source->path;
        for (int i = 0; i < options->argc; i++) args[i + 1] = options->argv[i];
        pid_t pid;
        int error = posix_spawn(&pid, output, NULL, NULL, args, environ);
        result = 1;
        if (error) {
            fprintf(stderr, "bid: cannot run linked program: %s\n", strerror(error));
        } else {
            int status;
            pid_t waited;
            do {
                waited = waitpid(pid, &status, 0);
            } while (waited < 0 && errno == EINTR);
            if (waited < 0) perror("bid: linked program");
            else if (WIFEXITED(status)) result = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) {
                fprintf(stderr, "bid: linked program terminated by signal %d\n", WTERMSIG(status));
                result = 128 + WTERMSIG(status);
            }
        }
    }
    unlink(output);
    rmdir(dir);
    return result;
}

static int compile_source(Source *source, const Options *options) {
    /* Frontend errors unwind to here before any LLVM resources are acquired. */
    switch (setjmp(source->compilation->on_error)) {
        case 0: break;
        case FRONTEND_WIDEN:
            /* Rebuild all bindings and format strings at the new ABI. This
               can happen only once, before any backend objects are live. */
            source->compilation->wide = true;
            if (options->cache_info) fputs("bid: inferred i64 from arithmetic or native result\n", stderr);
            break;
        default: return 1;
    }
    if (options->root) {
        struct stat info;
        if (stat(options->root, &info) || !S_ISDIR(info.st_mode)) {
            fprintf(stderr, "bid: invalid module root '%s'\n", options->root);
            return 1;
        }
    }
    InputMode mode = options->command == CMD_EVAL ? INPUT_EVAL
                    : (options->library || options->shared) ? INPUT_MODULE : INPUT_PROGRAM;
    Cache *cache = NULL;
    if (options->target == TARGET_NATIVE && !options->shared && !options->bitcode_count && !options->no_cache &&
        mode != INPUT_EVAL && strcmp(options->input, "-") &&
        options->command != CMD_DEPS) {
        cache = cache_open(source, options->optimization, options->cache_info);
    }
    Module *modules = load_modules(source, mode, options->root, cache);
    if (options->command == CMD_DEPS) {
        for (Module *m = modules; m; m = m->next) {
            if (puts(m->source->path) == EOF) return 1;
        }
        return fflush(stdout) == EOF ? 1 : 0;
    }
    /* Select a single ABI before folding constants or consulting the IR cache. */
    if (!options->wide && !options->narrow) {
        for (Module *m = modules; m; m = m->next) {
            if (m->source->needs_wide) {
                source->compilation->wide = true;
                break;
            }
        }
    }
    if (options->command == CMD_CHECK) {
        if (!cache && options->cache_info) fputs("bid: check cache disabled\n", stderr);
        if (!cache || !cache_checked(cache, modules, options->library)) {
            analyze(source, modules, options->library);
            if (cache) cache_save_check(cache, options->library);
        }
        if (!options->quiet) fprintf(stderr, "检查通过 %s\n", source->path);
        return 0;
    }
    bool linked_run = options->command == CMD_RUN && (options->link_count || options->bitcode_count || options->cxx);
    Backend backend = {.incremental = cache && options->incremental, .target = options->target,
                       .bitcode_count = options->bitcode_count, .bitcode = options->bitcode};
    Cache *whole = backend.incremental ? NULL : cache;
    Artifact artifact = {.backend = &backend, .cache = whole};
    if (whole && (options->command == CMD_BUILD || options->command == CMD_OBJ || linked_run)) {
        artifact.object = cache_object(cache, modules, &artifact.size);
        if (artifact.object) {
            int status = linked_run ? run_linked(source, modules, options, &artifact)
                                    : write_artifact(source, modules, options, &artifact);
            free(artifact.object);
            return status;
        }
    }
    bool hit = whole && cache_load(whole, modules, &backend);
    if (options->cache_info) {
        fprintf(stderr, "bid: cache %s\n", backend.incremental ? "incremental" : !cache ? "disabled" : hit ? "hit" : "miss");
    }
    Program *program = hit ? NULL : analyze(source, modules, false);
    if (program) program->cache = cache;
    if (program && program->runtime && options->command == CMD_BUILD) {
        if (!target_linux(options->target)) {
            fputs("bid: this target cannot link the POSIX Bid runtime\n", stderr);
            return 1;
        }
        if (options->target != TARGET_NATIVE && !options->link_count) {
            fputs("bid: Linux cross compilation requires --link with the target libbidrt.a "
                  "(build with -DBID_RUNTIME_ONLY=ON)\n", stderr);
            return 1;
        }
    }
    int result = 1;
    if (backend_compile(&backend, program, options->optimization)) {
        if (backend.incremental && !backend.parts && options->cache_info) {
            fputs("bid: no separable imports, compiling together\n", stderr);
        }
        if (whole && !hit && !cache_store(whole, &backend) && options->cache_info) {
            fputs("bid: cache write skipped\n", stderr);
        }
        if (options->command == CMD_RUN || options->command == CMD_EVAL) {
            LLVMValueRef main_fn = LLVMGetNamedFunction(backend.module, "main");
            bool native = LLVMGetStringAttributeAtIndex(main_fn, LLVMAttributeFunctionIndex,
                                                         "bid.native", 10) != NULL;
            result = linked_run || native ? run_linked(source, modules, options, &artifact)
                                          : backend_run(&backend, source->path, options->argc, options->argv);
        } else {
            result = write_artifact(source, modules, options, &artifact);
        }
    }
    backend_dispose(&backend);
    return result;
}

int run_driver(const Options *options) {
    for (size_t i = 0; i < options->link_count + options->bitcode_count; i++) {
        struct stat file;
        if (stat(link_input(options, i), &file) || !S_ISREG(file.st_mode)) {
            fprintf(stderr, "bid: expected regular native link input '%s'\n", link_input(options, i));
            return 1;
        }
    }
    Compilation compilation = {.wide = options->wide, .narrow = options->narrow, .target = options->target,
                               .shared = options->shared, .automatic = !options->wide && !options->narrow};
    Source source = {.path = options->input, .compilation = &compilation};
    int result;
    if (options->command == CMD_INIT) {
        result = init_project(&source, options);
    } else if (options->command == CMD_EVAL) {
        source.path = "<eval>";
        source.text = options->input;
        result = compile_source(&source, options);
    } else {
        bool use_stdin = !strcmp(source.path, "-");
        struct stat info;
        if (use_stdin) {
            source.path = "<stdin>";
        } else if (!stat(source.path, &info) && S_ISDIR(info.st_mode)) {
            source.path = entry_path(&source, source.path);
        }
        const char *failure = read_source(&source, use_stdin);
        if (failure) {
            fprintf(stderr, "bid: %s: %s\n", source.path, failure);
            result = 1;
        } else {
            result = compile_source(&source, options);
        }
    }
    free_arena(&compilation);
    return result;
}
