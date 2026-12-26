#include "cache.h"

#include <llvm-c/Analysis.h>
#include <llvm-c/BitReader.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Core.h>
#include <llvm-c/TargetMachine.h>
#include <inttypes.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct Cache {
    Source *entry;
    Module *modules;
    const char *directory;
    const char *path;
    char optimization;
    bool verbose;
    char identity[512];
};

enum { MAX_BITCODE_SIZE = 32 * 1024 * 1024 };

/* The checksum selects a slot and detects accidental damage. A hit always
   requires byte-for-byte equality of the complete source graph as well. */
static uint64_t checksum(const char *bytes, size_t length) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++) {
        h ^= (unsigned char)bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static const char *cache_directory(Source *source) {
    const char *dir = getenv("BID_CACHE_DIR");
    if (!dir) {
        const char *base = getenv("XDG_CACHE_HOME");
        if (!base || base[0] != '/') {
            const char *home = getenv("HOME");
            if (home && home[0] == '/') {
                base = join(source, home, "/.cache");
            } else {
                /* Headless builders may have no home directory. Only use a
                   sticky system temporary directory with a private child. */
                struct stat parent;
                if (lstat("/tmp", &parent) || !S_ISDIR(parent.st_mode) ||
                    parent.st_uid != 0 || !(parent.st_mode & S_ISVTX)) return NULL;
                char name[64];
                snprintf(name, sizeof(name), "/tmp/bid-cache-%ju", (uintmax_t)geteuid());
                dir = copy_text(source, name, strlen(name));
            }
        }
        if (!dir) {
            mkdir(base, 0700);
            dir = join(source, base, "/bid");
        }
    }
    if (!*dir) return NULL;
    mkdir(dir, 0700);
    struct stat info;
    if (lstat(dir, &info) || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() ||
        (info.st_mode & 0077)) return NULL;
    return dir;
}

static const char *cache_path(Cache *cache, Source *source, const char *suffix) {
    char *path = realpath(source->path, NULL);
    if (!path) return NULL;
    char slot[64];
    snprintf(slot, sizeof(slot), "/%016" PRIx64 "%s%s", checksum(path, strlen(path)),
             source->compilation->automatic ? "" : source->compilation->wide ? "-64" : "-32", suffix);
    free(path);
    return join(source, cache->directory, slot);
}

Cache *cache_open(Source *entry, char optimization, bool verbose) {
    struct stat compiler;
    if (stat("/proc/self/exe", &compiler)) return NULL;
    const char *dir = cache_directory(entry);
    if (!dir) return NULL;
    Cache *cache = allocate(entry, sizeof(*cache));
    cache->entry = entry;
    cache->directory = dir;
    cache->optimization = optimization;
    cache->verbose = verbose;
    char suffix[] = "-O0.bidc";
    suffix[2] = optimization;
    cache->path = cache_path(cache, entry, suffix);
    if (!cache->path) return NULL;
    char *triple = LLVMGetDefaultTargetTriple();
    int n = snprintf(cache->identity, sizeof(cache->identity),
                     "Bid-cache-4 %s LLVM %s %s num%s %ju %ju %jd %jd.%ld %jd.%ld",
                     BID_VERSION, BID_LLVM_VERSION, triple,
                     entry->compilation->automatic ? "auto" : entry->compilation->wide ? "64" : "32",
                     (uintmax_t)compiler.st_dev, (uintmax_t)compiler.st_ino, (intmax_t)compiler.st_size,
                     (intmax_t)compiler.st_mtim.tv_sec, compiler.st_mtim.tv_nsec,
                     (intmax_t)compiler.st_ctim.tv_sec, compiler.st_ctim.tv_nsec);
    LLVMDisposeMessage(triple);
    return n > 0 && (size_t)n < sizeof(cache->identity) ? cache : NULL;
}

/* NUL is forbidden in source files, so each path and source is self-delimiting.
   A final empty path terminates the ordered dependency list. */
static bool record(FILE *file, const char *text, bool writing) {
    size_t length = strlen(text) + 1;
    if (writing) return fwrite(text, 1, length, file) == length;
    char chunk[4096];
    while (length) {
        size_t n = length < sizeof(chunk) ? length : sizeof(chunk);
        if (fread(chunk, 1, n, file) != n || memcmp(chunk, text, n)) return false;
        text += n;
        length -= n;
    }
    return true;
}

/* The standalone IR contains declarations for the whole specialized program.
   Compare the ordered interface, including aliases and inlined macro values,
   but omit other files' function bodies and global initializer expressions.
   Initializers are emitted afresh into the entry point. */
static bool interface_record(FILE *file, Program *program, bool writing) {
    /* A different dependency may widen all modules without touching this one. */
    if (!record(file, program->source->compilation->wide ? "i64" : "i32", writing)) return false;
    if (!record(file, program->runtime ? "runtime" : "plain", writing)) return false;
    if (!record(file, program->guard_recursion ? "depth" : "plain", writing)) return false;
    for (Module *m = program->modules; m; m = m->next) {
        if (!record(file, m->name, writing) || !record(file, m->source->path, writing)) return false;
        for (Import *item = m->imports; item; item = item->next) {
            Module *target = item->call->imported;
            if (!record(file, target ? target->source->path : item->call->right->token.text, writing)) {
                return false;
            }
        }
        if (!record(file, "", writing)) return false;
        for (Symbol *s = m->globals; s; s = s->next) {
            const char *kind = is_module(s->type) ? "module" : s->constant ? "macro" : "global";
            if (!record(file, s->name, writing) || !record(file, kind, writing) ||
                !record(file, s->type->name, writing)) return false;
            if (s->constant) {
                Expr *literal = s->constant;
                char number[96];
                snprintf(number, sizeof(number), "%" PRId64 " %a", literal->integer, literal->real);
                const char *value = s->type == &type_str ? literal->token.text : number;
                if (!record(file, value, writing)) return false;
            }
        }
        if (!record(file, "", writing)) return false;
    }
    if (!record(file, "", writing)) return false;
    for (Function *f = program->functions; f; f = f->next) {
        char policy[16];
        snprintf(policy, sizeof(policy), "%c:%u", f->decl->optimization ? f->decl->optimization : '-',
                 f->decl->attributes);
        if (!record(file, f->decl->module->name, writing) ||
            !record(file, f->decl->token.text, writing) ||
            !record(file, policy, writing) ||
            !record(file, f->check_stack ? "guard" : "direct", writing) ||
            !record(file, f->result->name, writing)) return false;
        for (unsigned i = 0; i < f->decl->arity; i++) {
            /* A callee may start storing a collection without changing its type. */
            if (!record(file, f->params[i]->type->name, writing) ||
                !record(file, f->params[i]->escapes ? "escapes" : "local", writing)) return false;
        }
        if (!record(file, "", writing)) return false;
    }
    return record(file, "", writing);
}

static bool manifest(Cache *cache, FILE *file, Source *source, Program *program, bool writing) {
    if (!record(file, cache->identity, writing)) return false;
    if (source) {
        if (!record(file, source->text, writing)) return false;
        return !program || (record(file, source->path, writing) && interface_record(file, program, writing));
    }
    char level[] = {cache->optimization, 0};
    if (!record(file, level, writing)) return false;
    for (Package *p = cache->modules->package->project; p; p = p->next) {
        if (p->manifest && (!record(file, p->manifest->path, writing) ||
                            !record(file, p->manifest->text, writing))) return false;
    }
    if (!record(file, "", writing)) return false;
    for (Module *m = cache->modules; m; m = m->next) {
        if (!record(file, m->source->path, writing) || !record(file, m->source->text, writing) ||
            !record(file, m->name, writing)) return false;
        /* File aliases can change a binding without changing graph order. */
        for (Import *item = m->imports; item; item = item->next) {
            Module *target = item->call->imported;
            if (target && !record(file, target->source->path, writing)) return false;
        }
        if (!record(file, "", writing)) return false;
    }
    return record(file, "", writing);
}

static char *read_cache(Cache *cache, const char *path, Source *source,
                        Program *program, size_t *length) {
    struct stat info;
    if (!path) return NULL;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return NULL;
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
        (info.st_mode & 0077)) {
        close(fd);
        return NULL;
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        return NULL;
    }
    uint64_t header[2];
    char *bytes = NULL;
    if (manifest(cache, file, source, program, false) && fread(header, sizeof(header), 1, file) == 1 &&
        header[0] && header[0] <= MAX_BITCODE_SIZE) {
        *length = (size_t)header[0];
        bytes = malloc(*length);
        if (bytes && (fread(bytes, 1, *length, file) != *length || getc(file) != EOF ||
                      ferror(file) || checksum(bytes, *length) != header[1])) {
            free(bytes);
            bytes = NULL;
        }
    }
    fclose(file);
    return bytes;
}

static bool write_cache(Cache *cache, const char *path, Source *source,
                        Program *program, const char *bytes, size_t length) {
    if (!path || !length || length > MAX_BITCODE_SIZE) return false;
    char *temp = join(cache->entry, path, ".XXXXXX");
    int fd = mkstemp(temp);
    if (fd < 0) return false;
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(temp);
        return false;
    }
    uint64_t header[] = {length, checksum(bytes, length)};
    bool ok = manifest(cache, file, source, program, true) &&
              fwrite(header, sizeof(header), 1, file) == 1 &&
              fwrite(bytes, 1, length, file) == length;
    if (fclose(file)) ok = false;
    if (ok && !rename(temp, path)) return true;
    unlink(temp);
    return false;
}

static const char *syntax_path(Cache *cache, Source *source, InputMode mode) {
    return cache_path(cache, source, mode == INPUT_MODULE ? "-module.bida" : "-entry.bida");
}

char *cache_read_syntax(Cache *cache, Source *source, InputMode mode, size_t *length) {
    return read_cache(cache, syntax_path(cache, source, mode), source, NULL, length);
}

bool cache_write_syntax(Cache *cache, Source *source, InputMode mode, const char *bytes, size_t length) {
    return write_cache(cache, syntax_path(cache, source, mode), source, NULL, bytes, length);
}

void cache_report(Cache *cache, const char *phase, Source *source, bool hit) {
    if (cache->verbose) {
        fprintf(stderr, "bid: %s %s %s\n", phase, hit ? "hit" : "miss", source->path);
    }
}

LLVMModuleRef cache_read_ir(Program *program, Module *owner, LLVMContextRef context) {
    Cache *cache = program->cache;
    Source *source = owner->source;
    const char *path = cache_path(cache, source, ".bidf");
    size_t length;
    char *bytes = read_cache(cache, path, source, program, &length);
    LLVMModuleRef module = NULL;
    if (bytes) {
        LLVMMemoryBufferRef buffer = LLVMCreateMemoryBufferWithMemoryRange(bytes, length, "bid", false);
        if (LLVMParseBitcodeInContext2(context, buffer, &module) ||
            LLVMVerifyModule(module, LLVMReturnStatusAction, NULL)) {
            if (module) LLVMDisposeModule(module);
            module = NULL;
        }
        LLVMDisposeMemoryBuffer(buffer);
        free(bytes);
    }
    cache_report(cache, "module IR", source, module != NULL);
    return module;
}

void cache_write_ir(Program *program, Module *owner, LLVMModuleRef module) {
    if (LLVMVerifyModule(module, LLVMReturnStatusAction, NULL)) return;
    Cache *cache = program->cache;
    Source *source = owner->source;
    const char *path = cache_path(cache, source, ".bidf");
    LLVMMemoryBufferRef buffer = LLVMWriteBitcodeToMemoryBuffer(module);
    write_cache(cache, path, source, program, LLVMGetBufferStart(buffer), LLVMGetBufferSize(buffer));
    LLVMDisposeMemoryBuffer(buffer);
}

/* Separate payload kinds even if a cache file is accidentally renamed. */
static Cache artifact_cache(Cache *cache, const char *kind) {
    Cache entry = *cache;
    entry.path = join(cache->entry, cache->path, kind);
    size_t n = strlen(entry.identity);
    if (n + strlen(kind) >= sizeof(entry.identity)) entry.path = NULL;
    else strcpy(entry.identity + n, kind);
    return entry;
}

bool cache_checked(Cache *cache, Module *modules, bool library) {
    cache->modules = modules;
    Cache entry = artifact_cache(cache, library ? ".lib.bidv" : ".bidv");
    size_t length;
    char *data = read_cache(&entry, entry.path, NULL, NULL, &length);
    bool hit = data && length == 2 && !memcmp(data, "ok", 2);
    free(data);
    cache_report(cache, "check cache", cache->entry, hit);
    return hit;
}

void cache_save_check(Cache *cache, bool library) {
    Cache entry = artifact_cache(cache, library ? ".lib.bidv" : ".bidv");
    write_cache(&entry, entry.path, NULL, NULL, "ok", 2);
}

char *cache_object(Cache *cache, Module *modules, size_t *size) {
    cache->modules = modules;
    Cache entry = artifact_cache(cache, ".bido");
    char *bytes = read_cache(&entry, entry.path, NULL, NULL, size);
    cache_report(cache, "object cache", cache->entry, bytes != NULL);
    return bytes;
}

void cache_save_object(Cache *cache, const char *data, size_t size) {
    Cache entry = artifact_cache(cache, ".bido");
    write_cache(&entry, entry.path, NULL, NULL, data, size);
}

static Cache module_object_cache(Program *program, Module *owner) {
    char suffix[] = "-O0.bidm";
    suffix[2] = program->cache->optimization;
    Cache cache = artifact_cache(program->cache, suffix);
    if (cache.path) cache.path = cache_path(&cache, owner->source, suffix);
    return cache;
}

LLVMMemoryBufferRef cache_read_part(Program *program, Module *owner) {
    Cache cache = module_object_cache(program, owner);
    size_t length;
    char *data = read_cache(&cache, cache.path, owner->source, program, &length);
    cache_report(&cache, "module object", owner->source, data != NULL);
    if (!data) return NULL;
    LLVMMemoryBufferRef bytes = LLVMCreateMemoryBufferWithMemoryRangeCopy(data, length, "bid");
    free(data);
    return bytes;
}

void cache_write_part(Program *program, Module *owner, LLVMMemoryBufferRef bytes) {
    Cache cache = module_object_cache(program, owner);
    write_cache(&cache, cache.path, owner->source, program,
                LLVMGetBufferStart(bytes), LLVMGetBufferSize(bytes));
}

bool cache_load(Cache *cache, Module *modules, Backend *backend) {
    cache->modules = modules;
    size_t length;
    char *bytes = read_cache(cache, cache->path, NULL, NULL, &length);
    if (!bytes) return false;
    LLVMMemoryBufferRef buffer = LLVMCreateMemoryBufferWithMemoryRange(bytes, length, "bid", false);
    LLVMContextRef context = LLVMContextCreate();
    LLVMModuleRef module = NULL;
    bool hit = LLVMParseBitcodeInContext2(context, buffer, &module) == 0;
    if (hit) {
        backend->context = context;
        backend->module = module;
    } else {
        LLVMContextDispose(context);
    }
    LLVMDisposeMemoryBuffer(buffer);
    free(bytes);
    return hit;
}

bool cache_store(Cache *cache, Backend *backend) {
    LLVMMemoryBufferRef buffer = LLVMWriteBitcodeToMemoryBuffer(backend->module);
    bool ok = write_cache(cache, cache->path, NULL, NULL, LLVMGetBufferStart(buffer), LLVMGetBufferSize(buffer));
    LLVMDisposeMemoryBuffer(buffer);
    return ok;
}
