#include "module.h"
#include "library.h"
#include "syntax_cache.h"

#include <ctype.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

typedef struct LoadedFile {
    Module module;
    bool loading;
    bool physical;
    dev_t device;
    ino_t inode;
    struct LoadedFile *next;
} LoadedFile;

typedef struct {
    Cache *cache;
    LoadedFile *files;
    Module **tail;
    unsigned depth;
} Loader;

static Stmt **declaration_slot(Module *module, const char *name) {
    size_t hash = 5381;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        hash = (hash * 33) ^ *p;
    }
    size_t i = hash & module->mask;
    while (module->declarations[i] && strcmp(module->declarations[i]->token.text, name)) {
        i = (i + 1) & module->mask;
    }
    return &module->declarations[i];
}

Stmt *module_declaration(Module *module, const char *name) {
    return *declaration_slot(module, name);
}

static const char *module_path(Source *source, Token token) {
    char *relative = join(source, token.text, ".bid");
    bool start = true;
    for (size_t i = 0; token.text[i]; i++) {
        unsigned char c = (unsigned char)token.text[i];
        if (!start && c == '.') {
            relative[i] = '/';
            start = true;
        } else if (identifier_start(c) || (!start && isdigit(c))) {
            start = false;
        } else {
            error_at(source, token.at, "invalid module path '%s'", token.text);
        }
    }
    if (start) error_at(source, token.at, "invalid module path '%s'", token.text);
    return relative;
}

static Module *visit(Loader *loader, Source *source, const char *name, InputMode mode,
                     const struct stat *identity, Package *package);

static Module *resolve_import(Loader *loader, Module *home, Expr *call) {
    Source *source = home->source;
    Expr *arg = call->right;
    if (call->count != 1 || arg->kind != EX_LITERAL || arg->token.kind != TK_STRING) {
        error_at(source, call->token.at, "import expects one literal module path");
    }
    Token token = arg->token;
    const char *name = token.text;
    const char *relative = module_path(source, token);
    Package *package = import_package(home->package, source, token, &relative);
    const char *path = join(source, package->root, relative);
    struct stat identity;
    bool exists = stat(path, &identity) == 0;
    if (!exists && errno != ENOENT && errno != ENOTDIR) {
        error_at(source, token.at, "cannot resolve '%s': %s", path, strerror(errno));
    }
    if (!strcmp(name, "std") || !strncmp(name, "std.", 4)) {
        if (exists) {
            error_at(source, token.at, "project file '%s' conflicts with the standard library", path);
        }
        if (!library_module(name)) {
            error_at(source, token.at, "unknown module '%s'", name);
        }
        return NULL;
    }
    if (!exists || !S_ISREG(identity.st_mode)) {
        error_at(source, token.at, "unknown module '%s' (expected '%s')", name, path);
    }

    /* File identity also handles imports through two different filesystem aliases. */
    for (LoadedFile *file = loader->files; file; file = file->next) {
        if (file->physical && file->device == identity.st_dev && file->inode == identity.st_ino) {
            if (file->loading) {
                error_at(source, token.at, "circular import '%s': already loading '%s'",
                         name, file->module.source->path);
            }
            if (file->module.package != package) {
                error_at(source, token.at, "file '%s' belongs to more than one package", path);
            }
            return &file->module;
        }
    }
    if (loader->depth >= 128) error_at(source, token.at, "import nesting too deep");
    Source *child = allocate(source, sizeof(*child));
    child->path = path;
    child->compilation = source->compilation;
    child->importer = source;
    child->import_at = token.at;
    const char *failure = read_source(child, false);
    if (failure) error_at(source, token.at, "cannot load '%s': %s", path, failure);
    if (package == home->package && package != package->project) {
        name = join(source, join(source, package->name, "."), name);
    }
    return visit(loader, child, name, INPUT_MODULE, &identity, package);
}

static Module *visit(Loader *loader, Source *source, const char *name, InputMode mode,
                     const struct stat *identity, Package *package) {
    LoadedFile *file = allocate(source, sizeof(*file));
    file->next = loader->files;
    loader->files = file;
    file->loading = true;
    if (identity) {
        file->physical = true;
        file->device = identity->st_dev;
        file->inode = identity->st_ino;
    }
    Module *module = &file->module;
    module->source = source;
    module->name = name;
    module->package = package;
    module->roots = parse_cached(loader->cache, source, mode, &module->imports);
    size_t count = 0, capacity = 8;
    for (Stmt *s = module->roots; s; s = s->next) count++;
    while (capacity / 2 < count) capacity *= 2;
    module->mask = capacity - 1;
    module->declarations = allocate(source, capacity * sizeof(Stmt *));
    for (Stmt *root = module->roots; root; root = root->next) {
        root->module = module;
        if (root->kind == ST_IMPLEMENT) continue;
        Stmt **slot = declaration_slot(module, root->token.text);
        if (!*slot) *slot = root; /* Keep first declaration for duplicate diagnostics. */
    }
    loader->depth++;
    for (Import *item = module->imports; item; item = item->next) {
        item->call->imported = resolve_import(loader, module, item->call);
    }
    loader->depth--;
    file->loading = false;
    *loader->tail = module;
    loader->tail = &module->next;
    return module;
}

Module *load_modules(Source *entry, InputMode mode, const char *root, Cache *cache) {
    Module *first = NULL;
    if (root) {
        size_t length = strlen(root);
        if (length && root[length - 1] != '/') root = join(entry, root, "/");
    } else {
        const char *slash = strrchr(entry->path, '/');
        root = slash ? copy_text(entry, entry->path, (size_t)(slash - entry->path + 1)) : "";
    }
    Loader loader = {.cache = cache, .tail = &first};
    struct stat identity;
    bool physical = !stat(entry->path, &identity) && S_ISREG(identity.st_mode);
    visit(&loader, entry, "<entry>", mode, physical ? &identity : NULL, project_package(entry, root));
    return first;
}
