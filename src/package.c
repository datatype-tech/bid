#include "package.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct Requirement {
    const char *name;
    const char *version;
    const char *directory;
    const char *at;
    Package *resolved;
    Requirement *next;
};

static bool valid_version(const char *version) {
    const char *p = version;
    for (unsigned part = 0; part < 3; part++) {
        if (part && *p++ != '.') return false;
        if (!isdigit((unsigned char)*p)) return false;
        if (*p == '0' && isdigit((unsigned char)p[1])) return false;
        do p++; while (isdigit((unsigned char)*p));
    }
    return !*p;
}

static const char *skip_space(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    return p;
}

static const char *word(Source *source, const char **cursor, const char *end) {
    const char *start = *cursor;
    const char *p = start;
    while (p < end && *p != ' ' && *p != '\t') p++;
    *cursor = skip_space(p, end);
    return copy_text(source, start, (size_t)(p - start));
}

static void parse_line(Package *package, const char *start, const char *end) {
    Source *source = package->manifest;
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) end--;
    const char *p = skip_space(start, end);
    if (p == end || *p == '#') return;
    const char *directive = word(source, &p, end);
    bool header = !strcmp(directive, "package");
    if (!header && strcmp(directive, "require")) {
        error_at(source, start, "expected 'package' or 'require' in bid.mod");
    }
    const char *at = p;
    const char *name = word(source, &p, end);
    if (!valid_identifier(name) || !strcmp(name, "std")) {
        error_at(source, at, "invalid package name '%s'", name);
    }
    const char *version_at = p;
    const char *version = word(source, &p, end);
    if (!valid_version(version)) {
        error_at(source, version_at, "expected an exact package version such as 1.2.3");
    }
    if (header) {
        if (package->name || package->requirements || p != end) {
            error_at(source, start, "expected one 'package name version' before requirements");
        }
        package->name = name;
        package->version = version;
        return;
    }
    if (package->name && !strcmp(name, package->name)) {
        error_at(source, at, "package '%s' cannot require itself", name);
    }
    for (Requirement *r = package->requirements; r; r = r->next) {
        if (!strcmp(r->name, name)) error_at(source, at, "duplicate requirement '%s'", name);
    }
    Requirement *r = allocate(source, sizeof(*r));
    r->name = name;
    r->version = version;
    r->at = at;
    if (p != end) r->directory = copy_text(source, p, (size_t)(end - p));
    r->next = package->requirements;
    package->requirements = r;
}

static void load_manifest(Package *package, Source *parent, const char *at) {
    const char *path = join(parent, package->root, "bid.mod");
    struct stat info;
    if (stat(path, &info)) {
        if (package == package->project && errno == ENOENT) return;
        error_at(parent, at, "cannot load package manifest '%s': %s", path, strerror(errno));
    }
    if (!S_ISREG(info.st_mode)) error_at(parent, at, "expected a regular file '%s'", path);
    Source *source = allocate(parent, sizeof(*source));
    package->manifest = source;
    source->path = path;
    source->compilation = parent->compilation;
    if (package != package->project) {
        source->importer = parent;
        source->import_at = at;
    }
    const char *failure = read_source(source, false);
    if (failure) error_at(parent, at, "cannot read '%s': %s", path, failure);
    validate_encoding(source);
    const char *p = source->text;
    while (*p) {
        const char *end = p + strcspn(p, "\n");
        parse_line(package, p, end);
        p = *end ? end + 1 : end;
    }
}

Package *project_package(Source *entry, const char *root) {
    Package *project = allocate(entry, sizeof(*project));
    project->root = root;
    project->project = project;
    load_manifest(project, entry, entry->text);
    return project;
}

/* Resolve only used packages. An omitted path selects a versioned directory
   in the project's local package store, shared by transitive requirements. */
static Package *resolve_package(Package *home, Requirement *r) {
    if (r->resolved) return r->resolved;
    Source *source = home->manifest;
    Package *selected = home->project;
    while (selected && (!selected->name || strcmp(selected->name, r->name))) {
        selected = selected->next;
    }
    if (selected && strcmp(selected->version, r->version)) {
        error_at(source, r->at, "conflicting versions of '%s': requested %s, already selected %s from %s",
                 r->name, r->version, selected->version, selected->manifest->path);
    }
    const char *directory = r->directory;
    if (directory) {
        if (directory[0] != '/') directory = join(source, home->root, directory);
    } else {
        const char *store = join(source, home->project->root, "bid_packages/");
        directory = join(source, join(source, store, r->name), join(source, "/", r->version));
    }
    char *canonical = realpath(directory, NULL);
    if (!canonical) error_at(source, r->at, "cannot find package '%s' %s at '%s': %s",
                             r->name, r->version, directory, strerror(errno));
    const char *root = join(source, canonical, "/");
    free(canonical);
    if (selected) {
        struct stat original, candidate;
        if (stat(*selected->root ? selected->root : ".", &original) || stat(root, &candidate) ||
            original.st_dev != candidate.st_dev || original.st_ino != candidate.st_ino) {
            error_at(source, r->at, "conflicting paths for package '%s': '%s' and '%s'",
                     r->name, selected->root, root);
        }
        r->resolved = selected;
        return selected;
    }
    Package *package = allocate(source, sizeof(*package));
    package->project = home->project;
    package->root = root;
    load_manifest(package, source, r->at);
    if (!package->name || strcmp(package->name, r->name) || strcmp(package->version, r->version)) {
        error_at(source, r->at, "expected package '%s' %s in '%s', found %s %s",
                 r->name, r->version, package->manifest->path,
                 package->name ? package->name : "no package declaration",
                 package->version ? package->version : "");
    }
    package->next = home->project->next;
    home->project->next = package;
    r->resolved = package;
    return package;
}

Package *import_package(Package *home, Source *source, Token token, const char **relative) {
    size_t length = strcspn(token.text, ".");
    for (Requirement *r = home->requirements; r; r = r->next) {
        if (strlen(r->name) != length || strncmp(r->name, token.text, length)) continue;
        Package *target = resolve_package(home, r);
        const char *submodule = token.text[length] ? *relative + length + 1 : "lib.bid";
        struct stat local, external;
        const char *path = join(source, home->root, *relative);
        if (!stat(path, &local) && S_ISREG(local.st_mode) &&
            (stat(join(source, target->root, submodule), &external) ||
             local.st_ino != external.st_ino || local.st_dev != external.st_dev)) {
            error_at(source, token.at, "module '%s' conflicts with package '%s'", path, r->name);
        }
        *relative = submodule;
        return target;
    }
    return home;
}
