#ifndef BID_CACHE_H
#define BID_CACHE_H

#include "backend.h"

/* Entries are optional. A miss leaves the backend empty for a normal compile. */
Cache *cache_open(Source *entry, char optimization, bool verbose);
bool cache_checked(Cache *cache, Module *modules, bool library);
void cache_save_check(Cache *cache, bool library);
char *cache_object(Cache *cache, Module *modules, size_t *size);
void cache_save_object(Cache *cache, const char *data, size_t size);
LLVMMemoryBufferRef cache_read_part(Program *program, Module *owner);
void cache_write_part(Program *program, Module *owner, LLVMMemoryBufferRef bytes);
bool cache_load(Cache *cache, Module *modules, Backend *backend);
bool cache_store(Cache *cache, Backend *backend);

char *cache_read_syntax(Cache *cache, Source *source, InputMode mode, size_t *length);
bool cache_write_syntax(Cache *cache, Source *source, InputMode mode, const char *bytes, size_t length);
void cache_report(Cache *cache, const char *phase, Source *source, bool hit);
LLVMModuleRef cache_read_ir(Program *program, Module *owner, LLVMContextRef context);
void cache_write_ir(Program *program, Module *owner, LLVMModuleRef module);

#endif
