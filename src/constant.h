#ifndef BID_CONSTANT_H
#define BID_CONSTANT_H

#include "parser.h"

/* Evaluate a type-checked macro expression into a standalone literal. */
Expr *fold_constant(Source *source, Expr *expr);

/* Only pure integer subexpressions can contribute a proven value. */
void infer_integer(Expr *expr, bool wide);

#endif
