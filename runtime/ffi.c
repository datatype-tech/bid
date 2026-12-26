#include "runtime.h"

#include <dlfcn.h>
#include <stdbool.h>
#include <string.h>

typedef struct {
    void *handle;
} ForeignLibrary;

static void cleanup_library(void *data) {
    ForeignLibrary *library = data;
    if (library->handle) dlclose(library->handle);
}

static void loader_error(const char *operation, const char *error) {
    bid_fail("%s: %s", operation, error && bid_utf8(error) ? error : "native loader error");
}

static ForeignLibrary *open_library(const char *path) {
    bid_clear_error();
    /* A slash requests an explicit pathname, bypassing the loader's normal
       search for a bare library name. NULL selects the current process. */
    if (path && !strchr(path, '/')) {
        bid_fail("ffi.open requires an explicit library path containing '/'");
        return NULL;
    }
    dlerror();
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        loader_error("dlopen", dlerror());
        return NULL;
    }
    ForeignLibrary *library = bid_alloc(sizeof(*library));
    library->handle = handle;
    bid_cleanup(cleanup_library, library);
    return library;
}

void *bid_ffi_open(const char *path) {
    return open_library(path);
}

void *bid_ffi_process(void) {
    return open_library(NULL);
}

static bool valid_library(ForeignLibrary *library) {
    bid_clear_error();
    if (library && library->handle) return true;
    bid_fail("invalid or closed native library");
    return false;
}

int32_t bid_ffi_close(void *data) {
    ForeignLibrary *library = data;
    if (!valid_library(library)) return 0;
    void *handle = library->handle;
    library->handle = NULL;
    dlerror();
    if (dlclose(handle)) {
        loader_error("dlclose", dlerror());
        return 0;
    }
    return 1;
}

static void *lookup_symbol(ForeignLibrary *library, const char *name) {
    if (!valid_library(library)) return NULL;
    if (!*name) {
        bid_fail("empty native symbol name");
        return NULL;
    }
    dlerror();
    void *address = dlsym(library->handle, name);
    const char *error = dlerror();
    if (error || !address) {
        loader_error("dlsym", error ? error : "null symbol address");
        return NULL;
    }
    return address;
}

int32_t bid_ffi_has(void *data, const char *name) {
    return lookup_symbol(data, name) != NULL;
}

/* POSIX dlsym provides an address but no signature. Copy the address into
   a typed function pointer without aliasing it through a void **. The caller
   must supply the correct C prototype for a trusted symbol. */
static bool resolve_function(ForeignLibrary *library, const char *name, void *fn, size_t size) {
    void *address = lookup_symbol(library, name);
    if (!address) return false;
    if (size != sizeof(address)) {
        bid_fail("unsupported native function pointer representation");
        return false;
    }
    memcpy(fn, &address, size);
    return true;
}

int32_t bid_ffi_call_i32(void *library, const char *name, int64_t value) {
    if (value < INT32_MIN || value > INT32_MAX) {
        bid_fail("native argument exceeds int32_t range");
        return 0;
    }
    int32_t (*fn)(int32_t);
    return resolve_function(library, name, &fn, sizeof(fn)) ? fn((int32_t)value) : 0;
}

int32_t bid_ffi_call_i32_0(void *library, const char *name) {
    int32_t (*fn)(void);
    return resolve_function(library, name, &fn, sizeof(fn)) ? fn() : 0;
}

double bid_ffi_call_double(void *library, const char *name, double value) {
    double (*fn)(double);
    return resolve_function(library, name, &fn, sizeof(fn)) ? fn(value) : 0;
}

double bid_ffi_call_double2(void *library, const char *name, double x, double y) {
    double (*fn)(double, double);
    return resolve_function(library, name, &fn, sizeof(fn)) ? fn(x, y) : 0;
}

int32_t bid_ffi_call_size(void *library, const char *name, const char *text) {
    size_t (*fn)(const char *);
    if (!resolve_function(library, name, &fn, sizeof(fn))) return 0;
    size_t size = fn(text);
    if (size > INT32_MAX) {
        bid_fail("native size_t result exceeds int32_t range");
        return 0;
    }
    return (int32_t)size;
}

int32_t bid_ffi_call_text(void *library, const char *name, const char *text) {
    int32_t (*fn)(const char *);
    return resolve_function(library, name, &fn, sizeof(fn)) ? fn(text) : 0;
}
