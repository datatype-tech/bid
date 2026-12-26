#ifndef BID_LINUX_LINK_H
#define BID_LINUX_LINK_H

#include "backend.h"
#include "cli.h"

bool linux_link(Source *source, NativePart *parts, const char *dir, char *object,
                char *output, char *runtime, const Options *options);

#endif
