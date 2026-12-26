#include "linux_link.h"
#include "runtime_archive.h"

#include <llvm-c/Core.h>
#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static bool run_tool(char **argv, const char *operation) {
    pid_t pid;
    int error = posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ);
    if (error) {
        fprintf(stderr, "bid: cannot run '%s': %s\n", argv[0], strerror(error));
        return false;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("bid: waiting for tool");
            return false;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        fprintf(stderr, "bid: %s failed\n", operation);
        return false;
    }
    return true;
}

static bool save(const char *path, const void *data, size_t size) {
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        return false;
    }
    bool ok = fwrite(data, 1, size, file) == size;
    if (fclose(file) || !ok) {
        perror(path);
        return false;
    }
    return true;
}

static char *object_path(Source *source, const char *dir, const char *prefix, size_t i) {
    char name[64];
    snprintf(name, sizeof(name), "/%s-%zu.o", prefix, i);
    return join(source, dir, name);
}

static bool shared_object(const char *name) {
    const char *suffix = strstr(name, ".so");
    if (!suffix) return false;
    suffix += 3;
    if (!*suffix) return true;
    if (*suffix != '.' || !suffix[1]) return false;
    return strspn(suffix, ".0123456789") == strlen(suffix);
}

/* Never feed a user-supplied path to the compiler as an option or @file.
   Compiling each source separately also keeps C++ mode out of C libraries. */
static bool prepare(Source *source, const Options *options, const char *dir,
                    char **args, size_t *n, char **temporary, bool *cxx) {
    for (size_t i = 0; i < options->link_count; i++) {
        const char *input = options->links[i];
        char *path = realpath(input, NULL);
        if (!path) {
            perror(input);
            return false;
        }
        char *absolute = copy_text(source, path, strlen(path));
        free(path);
        const char *base = strrchr(input, '/');
        base = base ? base + 1 : input;
        const char *ext = strrchr(base, '.');
        if (!ext) ext = "";
        bool cpp = !strcmp(ext, ".cpp") || !strcmp(ext, ".cc") || !strcmp(ext, ".cxx") ||
                   !strcmp(ext, ".C");
        if (cpp || !strcmp(ext, ".c")) {
            if (cpp) *cxx = true;
            char *obj = object_path(source, dir, "native", i);
            temporary[i] = obj;
            char level[] = {'-', 'O', options->optimization, 0};
            char *compile[] = {cpp ? "c++" : "cc", "-x", cpp ? "c++" : "c",
                               cpp ? "-std=c++17" : "-std=c17", level,
                               "-fPIC", "-c", absolute, "-o", obj, NULL};
            if (!run_tool(compile, "native compilation")) return false;
            args[(*n)++] = obj;
        } else if (!strcmp(ext, ".o") || !strcmp(ext, ".a") || shared_object(base)) {
            args[(*n)++] = absolute;
            /* An ELF SONAME can replace the full path in DT_NEEDED. */
            if (shared_object(base)) {
                char *parent = copy_text(source, absolute, (size_t)(strrchr(absolute, '/') - absolute + 1));
                if (!strpbrk(parent, ":$")) {
                    args[(*n)++] = "-Xlinker";
                    args[(*n)++] = "-rpath";
                    args[(*n)++] = "-Xlinker";
                    args[(*n)++] = parent;
                }
            }
        } else {
            fprintf(stderr, "bid: unsupported Linux link input '%s' (use .o, .a, .so, .c or .cpp)\n", input);
            return false;
        }
    }
    return true;
}

bool linux_link(Source *source, NativePart *parts, const char *dir, char *object,
                char *output, char *runtime, const Options *options) {
    if (!save(runtime, runtime_archive, sizeof(runtime_archive))) return false;
    size_t count = 0;
    for (NativePart *p = parts; p; p = p->next) count++;
    char **args = allocate(source, (count + 5 * options->link_count + 10) * sizeof(*args));
    size_t n = 1;
    args[n++] = object;
    for (NativePart *p = parts; p; p = p->next) {
        p->path = object_path(source, dir, "part", n);
        if (!save(p->path, LLVMGetBufferStart(p->bytes), LLVMGetBufferSize(p->bytes))) return false;
        args[n++] = p->path;
    }
    bool cxx = options->cxx;
    char **temporary = allocate(source, options->link_count * sizeof(*temporary));
    bool ok = prepare(source, options, dir, args, &n, temporary, &cxx);
    if (ok) {
        args[0] = cxx ? "c++" : "cc";
        char *tail[] = {runtime, "-Wl,--gc-sections", "-lm", "-pthread", "-ldl", "-o", output, NULL};
        memcpy(args + n, tail, sizeof(tail));
        ok = run_tool(args, "linking");
    }
    for (size_t i = 0; i < options->link_count; i++) {
        if (temporary[i]) unlink(temporary[i]);
    }
    return ok;
}
