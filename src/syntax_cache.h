#ifndef BID_SYNTAX_CACHE_H
#define BID_SYNTAX_CACHE_H

#include "cache.h"

Stmt *parse_cached(Cache *cache, Source *source, InputMode mode, Import **imports);

#endif
