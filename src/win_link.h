#ifndef BID_WIN_LINK_H
#define BID_WIN_LINK_H

#include "source.h"

/* object is Windows x64 COFF. dir is the driver's private staging directory. */
bool win_link(Source *source, const char *dir, const char *object, const char *output,
              const char *const *inputs, size_t count);

#endif
