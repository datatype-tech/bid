#ifndef BID_NATIVE_H
#define BID_NATIVE_H

#include "sema.h"

Type *check_native(Program *program, Source *source, Expr *call, Type *unknown);

#endif
