#include "codegen.h"
#include "cache.h"
#include "library.h"

#include <llvm-c/Linker.h>
#include <string.h>

typedef struct {
    Program *program;
    LLVMContextRef context;
    LLVMModuleRef module;
    LLVMBuilderRef builder;
    LLVMBuilderRef allocas;
    LLVMTypeRef i1, i32, i64, num, ptr, real, nothing;
    LLVMTypeRef *objects;
    LLVMValueRef *functions;
    LLVMValueRef *slots;

    Function *fn;
    LLVMValueRef current;
    LLVMValueRef self;
    LLVMValueRef environment;
    LLVMValueRef depth;
    LLVMValueRef stack_origin;
    LLVMBasicBlockRef tail_loop;
    LLVMValueRef *tail_params;
    Type *owner;
    LLVMBasicBlockRef break_to;
    LLVMBasicBlockRef continue_to;
} Generator;

static LLVMValueRef emit_expr(Generator *g, Expr *expr);
static void emit_stmt(Generator *g, Stmt *stmt);

static LLVMTypeRef llvm_type(Generator *g, Type *type) {
    if (type == &type_num) return g->num;
    if (type == &type_byte) return LLVMInt8TypeInContext(g->context);
    if (type == &type_char) return g->i32;
    if (type == &type_bool || type == &type_null) return g->i1;
    if (type == &type_str || type->handle) return g->ptr;
    if (type == &type_double) return g->real;
    if (type->method_owner && !type->callable->is_static) return g->ptr;
    if (type->callable && !type->callable->is_lambda) return LLVMStructTypeInContext(g->context, NULL, 0, false);
    if (type->element) return LLVMArrayType2(llvm_type(g, type->element), type->length);
    if (type->decl || type->callable || type->result_value) return g->objects[type->index];
    return g->nothing;
}

static LLVMValueRef number(Generator *g, int64_t value) {
    return LLVMConstInt(g->num, (uint64_t)value, 0);
}

static LLVMValueRef string(Generator *g, const char *value) {
    return LLVMBuildGlobalStringPtr(g->builder, value, "str");
}

static LLVMBasicBlockRef add_block(Generator *g, const char *name) {
    return LLVMAppendBasicBlockInContext(g->context, g->current, name);
}

static bool terminated(Generator *g) {
    return LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(g->builder)) != NULL;
}

static void jump(Generator *g, LLVMBasicBlockRef target) {
    if (!terminated(g)) {
        LLVMBuildBr(g->builder, target);
    }
}

/* Reuse one stack slot per definition even inside a loop. */
static LLVMValueRef stack_slot(Generator *g, LLVMTypeRef type, const char *name) {
    LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(g->current);
    LLVMValueRef first = LLVMGetFirstInstruction(entry);
    if (first) {
        LLVMPositionBuilderBefore(g->allocas, first);
    } else {
        LLVMPositionBuilderAtEnd(g->allocas, entry);
    }
    return LLVMBuildAlloca(g->allocas, type, name);
}

static LLVMValueRef call_external(Generator *g, const char *name, LLVMTypeRef result,
                                  LLVMValueRef *args, unsigned count, unsigned fixed, bool varargs) {
    LLVMValueRef fn = LLVMGetNamedFunction(g->module, name);
    if (!fn) {
        LLVMTypeRef *params = allocate(g->program->source, sizeof(*params) * fixed);
        for (unsigned i = 0; i < fixed; i++) {
            params[i] = LLVMTypeOf(args[i]);
        }
        fn = LLVMAddFunction(g->module, name, LLVMFunctionType(result, params, fixed, varargs));
    }
    return LLVMBuildCall2(g->builder, LLVMGlobalGetValueType(fn), fn, args, count, "");
}

static void runtime_guard(Generator *g, LLVMValueRef invalid, const char *message) {
    LLVMBasicBlockRef fail = add_block(g, "error");
    LLVMBasicBlockRef ok = add_block(g, "ok");
    LLVMBuildCondBr(g->builder, invalid, fail, ok);
    LLVMPositionBuilderAtEnd(g->builder, fail);
    Compilation *compilation = g->program->source->compilation;
    if (compilation->shared && compilation->target == TARGET_WASM32) {
        /* Standalone modules have no WASI stderr or process to exit. */
        call_external(g, "llvm.trap", g->nothing, NULL, 0, 0, false);
        LLVMBuildUnreachable(g->builder);
        LLVMPositionBuilderAtEnd(g->builder, ok);
        return;
    }
    LLVMValueRef text = string(g, message);
    if (compilation->target == TARGET_WINDOWS_X64) {
        call_external(g, "bid_win_error", g->nothing, &text, 1, 1, false);
    } else {
        LLVMValueRef args[] = {LLVMConstInt(g->i32, 2, 0), text};
        call_external(g, "dprintf", g->i32, args, 2, 2, true);
    }
    LLVMValueRef status = LLVMConstInt(g->i32, 1, 0);
    call_external(g, "exit", g->nothing, &status, 1, 1, false);
    LLVMBuildUnreachable(g->builder);
    LLVMPositionBuilderAtEnd(g->builder, ok);
}

/* Allocate escaping values in the program arena. LLVMSizeOf is evaluated
   after the backend installs the native target data layout. */
static LLVMValueRef heap_slot(Generator *g, LLVMTypeRef type) {
    LLVMValueRef size = LLVMSizeOf(type);
    return call_external(g, "bid_alloc", g->ptr, &size, 1, 1, false);
}

static LLVMValueRef local_slot(Generator *g, Symbol *symbol) {
    LLVMTypeRef type = llvm_type(g, symbol->type);
    LLVMValueRef slot = symbol->boxed ? heap_slot(g, type) : stack_slot(g, type, symbol->name);
    g->slots[symbol->index] = slot;
    return slot;
}

static LLVMValueRef convert_integer(Generator *g, LLVMValueRef value, LLVMTypeRef result) {
    return LLVMBuildIntCast2(g->builder, value, result, true, "integer");
}

static LLVMValueRef emit_cast(Generator *g, LLVMValueRef value, Type *target) {
    LLVMBuilderRef ir = g->builder;
    if (target == &type_byte || target == &type_char) {
        /* Compare before narrowing. An unsigned upper bound also excludes
           negative inputs. Surrogate code points are not Unicode scalars. */
        bool byte = target == &type_byte;
        LLVMValueRef last = number(g, byte ? 255 : 0x10ffff);
        LLVMValueRef invalid = LLVMBuildICmp(ir, LLVMIntUGT, value, last, "out.of.range");
        if (!byte) {
            LLVMValueRef delta = LLVMBuildSub(ir, value, number(g, 0xd800), "offset");
            LLVMValueRef surrogate = LLVMBuildICmp(ir, LLVMIntULT, delta, number(g, 0x800), "surrogate");
            invalid = LLVMBuildOr(ir, invalid, surrogate, "invalid.char");
        }
        runtime_guard(g, invalid, byte ? "bid: byte out of range\n" : "bid: invalid Unicode scalar\n");
        return LLVMBuildIntCast2(ir, value, llvm_type(g, target), false, target->name);
    }
    if (LLVMTypeOf(value) == llvm_type(g, target)) return value;
    if (target == &type_double) return LLVMBuildSIToFP(ir, value, g->real, "double");
    if (LLVMTypeOf(value) != g->real) return LLVMBuildZExt(ir, value, g->num, "num");
    double bound = g->num == g->i32 ? 0x1p31 : 0x1p63;
    LLVMValueRef low = LLVMBuildFCmp(ir, LLVMRealULT, value, LLVMConstReal(g->real, -bound), "low");
    LLVMValueRef high = LLVMBuildFCmp(ir, LLVMRealOGE, value, LLVMConstReal(g->real, bound), "high");
    runtime_guard(g, LLVMBuildOr(ir, low, high, "invalid"), "bid: numeric conversion out of range\n");
    return LLVMBuildFPToSI(ir, value, g->num, "num");
}

static LLVMValueRef runtime_argument(Generator *g, char code, LLVMValueRef value) {
    switch (code) {
        case 'b': return LLVMBuildZExt(g->builder, value, g->i32, "bool");
        case 'I': return convert_integer(g, value, g->i64);
        case 'i':
            if (g->num == g->i64) {
                LLVMValueRef narrowed = convert_integer(g, value, g->i32);
                LLVMValueRef wide = convert_integer(g, narrowed, g->i64);
                LLVMValueRef lost = LLVMBuildICmp(g->builder, LLVMIntNE, wide, value, "out.of.range");
                runtime_guard(g, lost, "bid: library argument exceeds i32 range\n");
                return narrowed;
            }
            return value;
        case 'D': return emit_cast(g, value, &type_double);
        default: return value;
    }
}

static LLVMValueRef runtime_call(Generator *g, const char *name, char code,
                                 LLVMValueRef *args, unsigned count) {
    LLVMTypeRef result = code == 'b' || code == 'i' ? g->i32 :
                         code == 'I' ? g->i64 : llvm_type(g, library_type(code));
    LLVMValueRef value = call_external(g, name, result, args, count, count, false);
    if (code == 'b') return LLVMBuildICmp(g->builder, LLVMIntNE, value, LLVMConstNull(g->i32), "ok");
    if (code == 'i' || code == 'I') return convert_integer(g, value, g->num);
    return value;
}

/* The depth bound alone is insufficient for by-value arrays. Sample the
   current frame, never a caller frame, so inlining and frame elision are OK. */
static LLVMValueRef frame_address(Generator *g) {
    if (g->program->source->compilation->target == TARGET_WASM32) {
        LLVMValueRef slot = stack_slot(g, g->i32, "stack.marker");
        return LLVMBuildPtrToInt(g->builder, slot, g->i64, "stack.addr");
    }
    const char name[] = "llvm.frameaddress";
    unsigned id = LLVMLookupIntrinsicID(name, sizeof(name) - 1);
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(g->module, id, &g->ptr, 1);
    LLVMValueRef zero = LLVMConstNull(g->i32);
    LLVMValueRef ptr = LLVMBuildCall2(g->builder, LLVMGlobalGetValueType(fn), fn, &zero, 1, "frame");
    return LLVMBuildPtrToInt(g->builder, ptr, g->i64, "stack.addr");
}

static unsigned append_guard(Generator *g, LLVMValueRef *args, unsigned count) {
    if (g->depth) {
        args[count++] = g->depth;
        args[count++] = g->stack_origin;
    }
    return count;
}

/* Both tests and worker tasks can outlive the registering stack frame. */
static LLVMValueRef emit_callback(Generator *g, Function *target, LLVMValueRef value,
                                  LLVMValueRef *environment) {
    LLVMBuilderRef ir = g->builder;
    LLVMValueRef fn = g->functions[target->index];
    bool test = target->result == &type_bool;
    LLVMTypeRef signature = LLVMFunctionType(test ? g->i32 : g->i64, &g->ptr, 1, false);
    LLVMValueRef thunk = LLVMAddFunction(g->module, "bid.callback", signature);
    LLVMSetLinkage(thunk, LLVMInternalLinkage);
    unsigned count = LLVMCountParams(fn) - (g->program->guard_recursion ? 2 : 0);
    *environment = count ? heap_slot(g, LLVMTypeOf(value)) : LLVMConstNull(g->ptr);
    if (count) LLVMBuildStore(ir, value, *environment);
    LLVMBasicBlockRef saved = LLVMGetInsertBlock(ir);
    LLVMPositionBuilderAtEnd(ir, LLVMAppendBasicBlockInContext(g->context, thunk, "entry"));
    LLVMValueRef args[3];
    if (count) args[0] = LLVMBuildLoad2(ir, LLVMTypeOf(value), LLVMGetParam(thunk, 0), "env");
    /* The callback can run later or on another thread. */
    if (g->program->guard_recursion) {
        args[count++] = LLVMConstNull(g->i32);
        args[count++] = frame_address(g);
    }
    LLVMValueRef result = LLVMBuildCall2(ir, LLVMGlobalGetValueType(fn), fn, args, count, "value");
    LLVMBuildRet(ir, test ? LLVMBuildZExt(ir, result, g->i32, "result") :
                             convert_integer(g, result, g->i64));
    LLVMPositionBuilderAtEnd(ir, saved);
    return thunk;
}

static LLVMValueRef emit_library(Generator *g, Expr *expr) {
    const LibraryFunction *fn = expr->library;
    LLVMValueRef *args = allocate(g->program->source, (expr->count + 2) * sizeof(*args));
    unsigned n = 0;
    Expr *receiver = expr->left->left;
    if (!receiver->type->standard) args[n++] = emit_expr(g, receiver);
    /* The first two native arguments exist only in the frontend. */
    Expr *first = !strcmp(fn->module, "native") ? expr->right->next->next : expr->right;
    for (Expr *arg = first; arg; arg = arg->next) {
        LLVMValueRef value = emit_expr(g, arg);
        if (fn->params[n] == 'c' || fn->params[n] == 'w') {
            args[n] = emit_callback(g, expr->target, value, &args[n + 1]);
            n += 2;
        } else {
            args[n] = runtime_argument(g, fn->params[n], value);
            n++;
        }
    }
    if (g->num == g->i64 && !strcmp(fn->symbol, "bid_json_integer")) {
        return runtime_call(g, "bid_json_integer64", 'I', args, n);
    }
    if (g->num == g->i32 && !strcmp(fn->symbol, "bid_math_abs_int")) {
        args[0] = convert_integer(g, args[0], g->i32);
        return runtime_call(g, "bid_math_abs_i32", 'i', args, n);
    }
    return runtime_call(g, fn->symbol, fn->result, args, n);
}

static LLVMValueRef emit_binary(Generator *g, int op, Type *type, LLVMValueRef a, LLVMValueRef b) {
    LLVMBuilderRef ir = g->builder;
    if (type == &type_byte) {
        a = LLVMBuildZExt(ir, a, g->i32, "byte");
        b = LLVMBuildZExt(ir, b, g->i32, "byte");
    }
    if (type == &type_double) {
        switch (op) {
            case '+': case TK_ADD_SET: case TK_INC: return LLVMBuildFAdd(ir, a, b, "add");
            case '-': case TK_SUB_SET: case TK_DEC: return LLVMBuildFSub(ir, a, b, "sub");
            case '*': case TK_MUL_SET: return LLVMBuildFMul(ir, a, b, "mul");
            case '/': case TK_DIV_SET: return LLVMBuildFDiv(ir, a, b, "div");
            case TK_EQ: return LLVMBuildFCmp(ir, LLVMRealOEQ, a, b, "eq");
            case TK_NE: return LLVMBuildFCmp(ir, LLVMRealUNE, a, b, "ne");
            case '<': return LLVMBuildFCmp(ir, LLVMRealOLT, a, b, "lt");
            case '>': return LLVMBuildFCmp(ir, LLVMRealOGT, a, b, "gt");
            case TK_LE: return LLVMBuildFCmp(ir, LLVMRealOLE, a, b, "le");
            case TK_GE: return LLVMBuildFCmp(ir, LLVMRealOGE, a, b, "ge");
        }
    }
    if (type == &type_str) {
        LLVMValueRef args[] = {a, b};
        if (op == '+' || op == TK_ADD_SET) {
            return call_external(g, "bid_string_concat", g->ptr, args, 2, 2, false);
        }
        a = call_external(g, "strcmp", g->i32, args, 2, 2, false);
        b = LLVMConstNull(g->i32);
    }
    switch (op) {
        case '+': case TK_ADD_SET: case TK_INC: return LLVMBuildAdd(ir, a, b, "add");
        case '-': case TK_SUB_SET: case TK_DEC: return LLVMBuildSub(ir, a, b, "sub");
        case '*': case TK_MUL_SET: return LLVMBuildMul(ir, a, b, "mul");
        case '/': case TK_DIV_SET: case '%': case TK_MOD_SET: {
            LLVMValueRef zero = LLVMBuildICmp(ir, LLVMIntEQ, b, number(g, 0), "zero");
            runtime_guard(g, zero, "bid: integer division by zero\n");
            LLVMValueRef min = LLVMBuildICmp(ir, LLVMIntEQ, a, number(g, g->num == g->i32 ? INT32_MIN : INT64_MIN), "min");
            LLVMValueRef neg = LLVMBuildICmp(ir, LLVMIntEQ, b, number(g, -1), "minus.one");
            runtime_guard(g, LLVMBuildAnd(ir, min, neg, "overflow"), "bid: integer division overflow\n");
            if (op == '%' || op == TK_MOD_SET) {
                return LLVMBuildSRem(ir, a, b, "rem");
            }
            return LLVMBuildSDiv(ir, a, b, "div");
        }
        case TK_EQ: return LLVMBuildICmp(ir, LLVMIntEQ, a, b, "eq");
        case TK_NE: return LLVMBuildICmp(ir, LLVMIntNE, a, b, "ne");
        case '<': return LLVMBuildICmp(ir, LLVMIntSLT, a, b, "lt");
        case '>': return LLVMBuildICmp(ir, LLVMIntSGT, a, b, "gt");
        case TK_LE: return LLVMBuildICmp(ir, LLVMIntSLE, a, b, "le");
        case TK_GE: return LLVMBuildICmp(ir, LLVMIntSGE, a, b, "ge");
    }
    return NULL;
}

/* The unevaluated arm of && or || reuses the condition itself. */
static LLVMValueRef emit_choice(Generator *g, Expr *expr) {
    LLVMBuilderRef ir = g->builder;
    LLVMValueRef condition = emit_expr(g, expr->left);
    LLVMBasicBlockRef blocks[] = {add_block(g, "then"), add_block(g, "else")};
    LLVMBasicBlockRef end = add_block(g, "choice.end");
    LLVMBuildCondBr(ir, condition, blocks[0], blocks[1]);
    Expr *arms[] = {expr->right, expr->alternative};
    if (expr->token.kind == TK_OR) {
        arms[0] = NULL;
        arms[1] = expr->right;
    }
    LLVMValueRef values[2];
    for (int i = 0; i < 2; i++) {
        LLVMPositionBuilderAtEnd(ir, blocks[i]);
        values[i] = arms[i] ? emit_expr(g, arms[i]) : condition;
        if (expr->type == &type_double) values[i] = emit_cast(g, values[i], &type_double);
        blocks[i] = LLVMGetInsertBlock(ir);
        LLVMBuildBr(ir, end);
    }
    LLVMPositionBuilderAtEnd(ir, end);
    LLVMValueRef phi = LLVMBuildPhi(ir, LLVMTypeOf(values[0]), "choice");
    LLVMAddIncoming(phi, values, blocks, 2);
    return phi;
}

static LLVMValueRef printable(Generator *g, Type *type, LLVMValueRef value) {
    if (type == &type_byte) return LLVMBuildZExt(g->builder, value, g->i32, "byte");
    if (type == &type_char) {
        LLVMTypeRef buffer = LLVMArrayType2(LLVMInt8TypeInContext(g->context), 5);
        LLVMValueRef args[] = {value, stack_slot(g, buffer, "utf8")};
        return call_external(g, "bid_char_text", g->ptr, args, 2, 2, false);
    }
    if (type == &type_null) return string(g, "null");
    if (type == &type_bool) {
        return LLVMBuildSelect(g->builder, value, string(g, "true"), string(g, "false"), "bool.str");
    }
    return value;
}

static void emit_print(Generator *g, Expr *expr) {
    LLVMValueRef *args = allocate(g->program->source, (expr->count + 1) * sizeof(*args));
    args[0] = string(g, expr->format);
    unsigned count = 1;
    Expr *arg = expr->right;
    if (arg && arg->kind == EX_LITERAL && arg->type == &type_str) {
        arg = arg->next;
    }
    for (; arg; arg = arg->next) {
        LLVMValueRef value = emit_expr(g, arg);
        args[count++] = printable(g, arg->type, value);
    }
    call_external(g, "printf", g->i32, args, count, 1, true);
}

/* Count UTF-8 leading bytes, so "Bid语言" has length 5. */
static LLVMValueRef emit_length(Generator *g, LLVMValueRef str) {
    LLVMBuilderRef ir = g->builder;
    LLVMTypeRef byte = LLVMInt8TypeInContext(g->context);
    LLVMBasicBlockRef start = LLVMGetInsertBlock(ir);
    LLVMBasicBlockRef test = add_block(g, "length.test");
    LLVMBasicBlockRef body = add_block(g, "length.body");
    LLVMBasicBlockRef end = add_block(g, "length.end");
    LLVMBuildBr(ir, test);
    LLVMPositionBuilderAtEnd(ir, test);
    LLVMValueRef cursor = LLVMBuildPhi(ir, g->ptr, "cursor");
    LLVMValueRef count = LLVMBuildPhi(ir, g->num, "length");
    LLVMValueRef ch = LLVMBuildLoad2(ir, byte, cursor, "ch");
    LLVMBuildCondBr(ir, LLVMBuildICmp(ir, LLVMIntEQ, ch, LLVMConstNull(byte), "nul"), end, body);
    LLVMPositionBuilderAtEnd(ir, body);
    LLVMValueRef mask = LLVMBuildAnd(ir, ch, LLVMConstInt(byte, 0xc0, 0), "mask");
    LLVMValueRef lead = LLVMBuildICmp(ir, LLVMIntNE, mask, LLVMConstInt(byte, 0x80, 0), "lead");
    LLVMValueRef step = number(g, 1);
    LLVMValueRef next = LLVMBuildGEP2(ir, byte, cursor, &step, 1, "next");
    LLVMValueRef length = LLVMBuildAdd(ir, count, LLVMBuildZExt(ir, lead, g->num, "inc"), "total");
    LLVMBuildBr(ir, test);
    LLVMBasicBlockRef blocks[] = {start, body};
    LLVMValueRef pointers[] = {str, next};
    LLVMValueRef counts[] = {number(g, 0), length};
    LLVMAddIncoming(cursor, pointers, blocks, 2);
    LLVMAddIncoming(count, counts, blocks, 2);
    LLVMPositionBuilderAtEnd(ir, end);
    return count;
}

static bool primary_base(Type *type, Type *base) {
    for (; type; type = type->base) {
        if (type == base) return true;
    }
    return false;
}

static LLVMValueRef parent_address(Generator *g, Type *type, Type *owner, LLVMValueRef storage) {
    if (primary_base(type, owner)) return storage;
    for (Type *t = type; t; t = t->base) {
        for (Parent *p = t->additional; p; p = p->next) {
            if (contains_base(p->type, owner)) {
                LLVMValueRef ptr = LLVMBuildStructGEP2(g->builder, llvm_type(g, t), storage, p->index, "base");
                return parent_address(g, p->type, owner, ptr);
            }
        }
    }
    return storage;
}

static LLVMValueRef field_address(Generator *g, Type *owner, LLVMValueRef base, Symbol *field) {
    if (field->field_owner) {
        base = parent_address(g, owner, field->field_owner, base);
        owner = field->field_owner;
    }
    return LLVMBuildStructGEP2(g->builder, llvm_type(g, owner), base, field->index, field->name);
}

static LLVMValueRef element_address(Generator *g, Type *type, LLVMValueRef base, LLVMValueRef i) {
    LLVMValueRef indices[] = {number(g, 0), i};
    return LLVMBuildGEP2(g->builder, llvm_type(g, type), base, indices, 2, "item.ptr");
}

static LLVMValueRef symbol_address(Generator *g, Symbol *symbol) {
    if (symbol->is_self) return g->self;
    if (symbol->capture_from) {
        LLVMValueRef ptr = field_address(g, g->fn->decl->callable_type, g->environment, symbol);
        return symbol->by_reference ? LLVMBuildLoad2(g->builder, g->ptr, ptr, "ref") : ptr;
    }
    if (symbol->is_field) return field_address(g, g->owner, g->self, symbol);
    return g->slots[symbol->index];
}

static LLVMValueRef read_symbol(Generator *g, Symbol *symbol) {
    LLVMTypeRef type = llvm_type(g, symbol->type);
    if (symbol->is_self && symbol->type->callable) {
        return symbol->type->field_count ? LLVMGetParam(g->current, 0) : LLVMConstNull(type);
    }
    return LLVMBuildLoad2(g->builder, type, symbol_address(g, symbol), symbol->name);
}

/* The statically selected function needs no runtime code pointer. Its value
   contains just a snapshot of the free variables, including nested closures. */
static LLVMValueRef emit_closure(Generator *g, Type *type) {
    LLVMValueRef env = LLVMConstNull(llvm_type(g, type));
    for (Symbol *s = type->captures; s; s = s->next) {
        if (is_module(s->type) || s->constant) continue;
        LLVMValueRef value = s->by_reference ? symbol_address(g, s->capture_from)
                                               : read_symbol(g, s->capture_from);
        env = LLVMBuildInsertValue(g->builder, env, value, s->index, "capture");
    }
    return env;
}

static LLVMValueRef address(Generator *g, Expr *expr) {
    Symbol *symbol = expr->symbol;
    if (expr->kind == EX_NAME) return symbol_address(g, symbol);
    if (expr->kind == EX_MEMBER) {
        if (!symbol->is_field) return g->slots[symbol->index];
        LLVMValueRef base = address(g, expr->left);
        return field_address(g, expr->left->type, base, symbol);
    }
    if (expr->kind == EX_INDEX) {
        Type *array = expr->left->type;
        LLVMValueRef base = address(g, expr->left);
        LLVMValueRef index = emit_expr(g, expr->right);
        LLVMValueRef invalid = LLVMBuildICmp(g->builder, LLVMIntUGE, index,
                                             number(g, array->length), "out.of.bounds");
        runtime_guard(g, invalid, "bid: array index out of bounds\n");
        return element_address(g, array, base, index);
    }
    LLVMValueRef value = emit_expr(g, expr);
    LLVMValueRef temp = stack_slot(g, LLVMTypeOf(value), "receiver");
    LLVMBuildStore(g->builder, value, temp);
    return temp;
}

/* The base layout is a prefix. Initialize the base completely before any
   derived field reads it, even for an implicit nested instance. */
static void init_object(Generator *g, Type *object, LLVMValueRef storage, Constructor *step,
                        LLVMValueRef *args) {
    if (object->base) {
        init_object(g, object->base, storage, step ? step->base : NULL, args);
    }
    Constructor *extra = step ? step->additional : NULL;
    for (Parent *p = object->additional; p; p = p->next) {
        LLVMValueRef ptr = LLVMBuildStructGEP2(g->builder, llvm_type(g, object), storage, p->index, "parent");
        init_object(g, p->type, ptr, extra, args);
        if (extra) extra = extra->next;
    }
    Generator fields = *g;
    fields.owner = object;
    fields.self = storage;
    for (Stmt *field = object->decl->body->body; field; field = field->next) {
        if (field->kind == ST_VAR) {
            LLVMValueRef value = emit_expr(&fields, field->expr);
            LLVMValueRef ptr = field_address(g, object, storage, field->symbol);
            LLVMBuildStore(g->builder, value, ptr);
        } else if (field->object && field->symbol) {
            LLVMValueRef ptr = field_address(g, object, storage, field->symbol);
            init_object(g, field->object, ptr, NULL, NULL);
        }
    }
    if (step && step->init) {
        /* A zero-argument base initializer shares the derived constructor's
           input array. Its hidden depth must not overwrite argument one. */
        LLVMValueRef empty[3];
        if (!step->init->decl->arity) args = empty;
        args[0] = storage;
        LLVMValueRef fn = g->functions[step->init->index];
        unsigned count = append_guard(g, args, step->init->decl->arity + 1);
        LLVMBuildCall2(g->builder, LLVMGlobalGetValueType(fn), fn, args, count, "");
    }
}

static LLVMValueRef emit_interface(Generator *g, Expr *expr) {
    LLVMValueRef value = emit_expr(g, expr->right);
    if (!expr->variant) return value;
    LLVMValueRef ptr = heap_slot(g, LLVMTypeOf(value));
    LLVMBuildStore(g->builder, value, ptr);
    LLVMValueRef box = LLVMGetUndef(llvm_type(g, expr->type));
    LLVMValueRef tag = LLVMConstInt(g->i32, expr->variant->tag, 0);
    box = LLVMBuildInsertValue(g->builder, box, tag, 0, "tagged");
    return LLVMBuildInsertValue(g->builder, box, ptr, 1, "interface");
}

static LLVMValueRef emit_dispatch(Generator *g, Expr *expr) {
    LLVMBuilderRef ir = g->builder;
    Dispatch *site = expr->dispatch;
    LLVMValueRef box = emit_expr(g, site->receiver);
    LLVMValueRef tag = LLVMBuildExtractValue(ir, box, 0, "tag");
    LLVMValueRef ptr = LLVMBuildExtractValue(ir, box, 1, "receiver");
    LLVMValueRef *args = allocate(g->program->source, (expr->count + 3) * sizeof(*args));
    unsigned n = 1;
    for (Expr *arg = expr->right; arg; arg = arg->next) args[n++] = emit_expr(g, arg);
    n = append_guard(g, args, n);
    LLVMBasicBlockRef invalid = add_block(g, "invalid.tag");
    LLVMBasicBlockRef end = add_block(g, "dispatch.end");
    LLVMValueRef branch = LLVMBuildSwitch(ir, tag, invalid, 0);
    LLVMPositionBuilderAtEnd(ir, invalid);
    LLVMBuildUnreachable(ir);
    LLVMPositionBuilderAtEnd(ir, end);
    LLVMValueRef result = expr->type == &type_void ? NULL :
        LLVMBuildPhi(ir, llvm_type(g, expr->type), "result");
    for (Target *t = site->targets; t; t = t->next) {
        LLVMBasicBlockRef block = add_block(g, "dispatch");
        LLVMAddCase(branch, LLVMConstInt(g->i32, t->variant->tag, false), block);
        LLVMPositionBuilderAtEnd(ir, block);
        Type *actual = t->variant->type;
        LLVMValueRef fn = g->functions[t->fn->index];
        unsigned offset = 0;
        if (actual->callable) {
            if (actual->field_count) args[0] = LLVMBuildLoad2(ir, llvm_type(g, actual), ptr, "env");
            else offset = 1;
        } else {
            args[0] = parent_address(g, actual, t->fn->owner, ptr);
        }
        LLVMValueRef value = LLVMBuildCall2(ir, LLVMGlobalGetValueType(fn), fn, args + offset, n - offset, "");
        if (result) LLVMAddIncoming(result, &value, &block, 1);
        LLVMBuildBr(ir, end);
    }
    LLVMPositionBuilderAtEnd(ir, end);
    return result;
}

static LLVMValueRef emit_call(Generator *g, Expr *expr) {
    if (expr->builtin == BUILTIN_RESULT) {
        call_external(g, "bid_clear_error", g->nothing, NULL, 0, 0, false);
        LLVMValueRef value = emit_expr(g, expr->right);
        LLVMValueRef ok = runtime_call(g, "bid_std_ok", 'b', NULL, 0);
        LLVMValueRef error = runtime_call(g, "bid_std_error", 's', NULL, 0);
        LLVMValueRef result = LLVMGetUndef(llvm_type(g, expr->type));
        result = LLVMBuildInsertValue(g->builder, result, value, 0, "value");
        result = LLVMBuildInsertValue(g->builder, result, ok, 1, "ok");
        return LLVMBuildInsertValue(g->builder, result, error, 2, "result");
    }
    if (expr->builtin == BUILTIN_INTERFACE) return emit_interface(g, expr);
    if (expr->builtin == BUILTIN_DISPATCH) return emit_dispatch(g, expr);
    if (expr->builtin == BUILTIN_LIBRARY) return emit_library(g, expr);
    if (expr->builtin == BUILTIN_CAST) return emit_cast(g, emit_expr(g, expr->right), expr->type);
    if (expr->builtin == BUILTIN_PRINT) {
        emit_print(g, expr);
        return NULL;
    }
    if (expr->builtin == BUILTIN_ECHO || expr->builtin == BUILTIN_LENGTH) {
        LLVMValueRef str = emit_expr(g, expr->left->left);
        if (expr->left->left->type->element) {
            return number(g, expr->left->left->type->length);
        }
        if (expr->builtin == BUILTIN_LENGTH) {
            return emit_length(g, str);
        }
        LLVMValueRef args[] = {string(g, "%s"), str};
        call_external(g, "printf", g->i32, args, 2, 1, true);
        return NULL;
    }
    LLVMValueRef *args = allocate(g->program->source, sizeof(*args) * (expr->count + 3));
    unsigned count = 0;
    LLVMValueRef storage = NULL;
    if (expr->builtin == BUILTIN_CONSTRUCT) {
        storage = stack_slot(g, llvm_type(g, expr->type), "object");
        args[count++] = storage;
    } else if (expr->builtin == BUILTIN_INVOKE) {
        LLVMValueRef env = emit_expr(g, expr->left);
        if (expr->left->type->field_count) args[count++] = env;
    } else if (expr->target->owner && !expr->target->decl->is_static) {
        Expr *receiver = expr->left->left;
        args[count++] = parent_address(g, receiver->type, expr->target->owner, address(g, receiver));
    }
    for (Expr *arg = expr->right; arg; arg = arg->next) {
        args[count++] = emit_expr(g, arg);
    }
    if (storage) {
        init_object(g, expr->type, storage, expr->constructors, args);
        return LLVMBuildLoad2(g->builder, llvm_type(g, expr->type), storage, "instance");
    }
    LLVMValueRef value = NULL;
    if (expr->target) {
        LLVMValueRef fn = g->functions[expr->target->index];
        count = append_guard(g, args, count);
        value = LLVMBuildCall2(g->builder, LLVMGlobalGetValueType(fn), fn, args, count, "");
    }
    return value;
}

static LLVMValueRef emit_expr(Generator *g, Expr *expr) {
    LLVMBuilderRef ir = g->builder;
    LLVMTypeRef type = llvm_type(g, expr->type);
    int op = expr->token.kind;
    if (is_module(expr->type)) {
        return NULL;
    }
    switch (expr->kind) {
        case EX_LAMBDA:
            return emit_closure(g, expr->type);
        case EX_ARRAY: {
            LLVMValueRef array = LLVMGetUndef(type);
            unsigned i = 0;
            for (Expr *item = expr->right; item; item = item->next) {
                LLVMValueRef value = emit_expr(g, item);
                if (expr->type->element == &type_double) value = emit_cast(g, value, &type_double);
                array = LLVMBuildInsertValue(ir, array, value, i++, "array");
            }
            return array;
        }
        case EX_LITERAL:
            if (expr->type == &type_str) {
                return string(g, expr->token.text);
            }
            if (expr->type == &type_double) {
                return LLVMConstReal(g->real, expr->real);
            }
            return LLVMConstInt(type, (uint64_t)expr->integer, 0);
        case EX_NAME:
            if (expr->symbol) return read_symbol(g, expr->symbol);
            return emit_closure(g, expr->type);
        case EX_INDEX:
        case EX_MEMBER:
            if (expr->type->method_owner && !expr->symbol) {
                LLVMValueRef value = emit_expr(g, expr->left);
                LLVMValueRef receiver = heap_slot(g, LLVMTypeOf(value));
                LLVMBuildStore(ir, value, receiver);
                return parent_address(g, expr->left->type, expr->type->method_owner, receiver);
            }
            if (expr->type->callable && !expr->symbol) return emit_closure(g, expr->type);
            return LLVMBuildLoad2(ir, type, address(g, expr), expr->token.text);
        case EX_CALL:
            return emit_call(g, expr);
        case EX_UNARY: {
            LLVMValueRef arg = emit_expr(g, expr->left);
            if (op == '!') return LLVMBuildNot(ir, arg, "not");
            if (op == '+') return arg;
            return type == g->real ? LLVMBuildFNeg(ir, arg, "neg") : LLVMBuildNeg(ir, arg, "neg");
        }
        case EX_CONDITIONAL:
            return emit_choice(g, expr);
        case EX_BINARY: {
            if (op == TK_AND || op == TK_OR) {
                return emit_choice(g, expr);
            }
            LLVMValueRef left = emit_expr(g, expr->left);
            LLVMValueRef right = emit_expr(g, expr->right);
            if (expr->left->type != expr->right->type) {
                left = emit_cast(g, left, &type_double);
                right = emit_cast(g, right, &type_double);
                return emit_binary(g, op, &type_double, left, right);
            }
            return emit_binary(g, op, expr->left->type, left, right);
        }
        case EX_POSTFIX:
        case EX_ASSIGN: {
            LLVMValueRef ptr = address(g, expr->left);
            LLVMValueRef old = op == '=' ? NULL : LLVMBuildLoad2(ir, type, ptr, "old");
            LLVMValueRef rhs = expr->right ? emit_expr(g, expr->right)
                                           : (type == g->real ? LLVMConstReal(type, 1) : number(g, 1));
            if (type == g->real) rhs = emit_cast(g, rhs, &type_double);
            LLVMValueRef value = old ? emit_binary(g, op, expr->type, old, rhs) : rhs;
            LLVMBuildStore(ir, value, ptr);
            return expr->kind == EX_POSTFIX ? old : value;
        }
        case EX_STATIC: return emit_closure(g, expr->type);
    }
    return NULL;
}

static void emit_if(Generator *g, Stmt *stmt) {
    LLVMValueRef condition = emit_expr(g, stmt->expr);
    LLVMBasicBlockRef yes = add_block(g, "if.then");
    LLVMBasicBlockRef end = add_block(g, "if.end");
    LLVMBasicBlockRef no = stmt->other ? add_block(g, "if.else") : end;
    LLVMBuildCondBr(g->builder, condition, yes, no);
    LLVMPositionBuilderAtEnd(g->builder, yes);
    emit_stmt(g, stmt->body);
    jump(g, end);
    if (stmt->other) {
        LLVMPositionBuilderAtEnd(g->builder, no);
        emit_stmt(g, stmt->other);
        jump(g, end);
    }
    LLVMPositionBuilderAtEnd(g->builder, end);
}

static void emit_loop(Generator *g, Stmt *stmt) {
    LLVMBuilderRef ir = g->builder;
    if (stmt->init && stmt->kind != ST_RANGE) {
        emit_stmt(g, stmt->init);
    }
    LLVMValueRef remaining = NULL;
    LLVMValueRef snapshot = NULL, length = NULL;
    LLVMValueRef start = NULL, limit = NULL, index = NULL;
    bool inclusive = stmt->token.kind == TK_RANGE_INCLUSIVE;
    if (stmt->kind == ST_RANGE && stmt->step) {
        /* Evaluate endpoints once, left to right, before binding the item. */
        start = emit_expr(g, stmt->expr);
        limit = emit_expr(g, stmt->step);
    } else if (stmt->kind == ST_REPEAT || stmt->kind == ST_RANGE) {
        LLVMValueRef count;
        if (stmt->kind == ST_RANGE) {
            LLVMValueRef array = emit_expr(g, stmt->expr);
            if (stmt->expr->type->handle) {
                LLVMValueRef args[] = {g->slots[stmt->symbol->index], array};
                snapshot = call_external(g, "bid_range_snapshot", g->ptr, args, 2, 2, false);
                length = runtime_call(g, "bid_collections_length", 'i', &snapshot, 1);
            } else {
                snapshot = stack_slot(g, LLVMTypeOf(array), "range");
                LLVMBuildStore(ir, array, snapshot);
                length = number(g, stmt->expr->type->length);
            }
            count = length;
        } else {
            count = emit_expr(g, stmt->expr);
            LLVMValueRef negative = LLVMBuildICmp(ir, LLVMIntSLT, count, number(g, 0), "negative");
            runtime_guard(g, negative, "bid: negative repeat count\n");
        }
        remaining = stack_slot(g, g->num, "remaining");
        LLVMBuildStore(ir, count, remaining);
    }

    LLVMBasicBlockRef initial = LLVMGetInsertBlock(ir);
    LLVMBasicBlockRef test = add_block(g, "loop.test");
    LLVMBasicBlockRef body = add_block(g, "loop.body");
    LLVMBasicBlockRef step = add_block(g, "loop.step");
    LLVMBasicBlockRef end = add_block(g, "loop.end");
    LLVMBuildBr(ir, stmt->kind == ST_DO ? body : test);
    LLVMPositionBuilderAtEnd(ir, test);
    LLVMValueRef condition;
    if (start) {
        index = LLVMBuildPhi(ir, g->num, "range.index");
        LLVMAddIncoming(index, &start, &initial, 1);
        condition = LLVMBuildICmp(ir, inclusive ? LLVMIntSLE : LLVMIntSLT, index, limit, "more");
    } else if (remaining) {
        LLVMValueRef value = LLVMBuildLoad2(ir, g->num, remaining, "count");
        condition = LLVMBuildICmp(ir, LLVMIntSGT, value, number(g, 0), "more");
    } else {
        condition = stmt->expr ? emit_expr(g, stmt->expr) : LLVMConstInt(g->i1, 1, 0);
    }
    LLVMBuildCondBr(ir, condition, body, end);
    LLVMPositionBuilderAtEnd(ir, body);
    if (index) {
        /* The user's mutable binding is independent of the induction value. */
        LLVMBuildStore(ir, index, local_slot(g, stmt->init->symbol));
    } else if (snapshot) {
        Symbol *item = stmt->init->symbol;
        Type *array = stmt->expr->type;
        LLVMTypeRef type = llvm_type(g, item->type);
        LLVMValueRef count = LLVMBuildLoad2(ir, g->num, remaining, "count");
        LLVMValueRef i = LLVMBuildSub(ir, length, count, "index");
        LLVMValueRef value;
        if (array->handle) {
            const char *getter = type == g->num ? "bid_collections_get_num" :
                type == g->real ? "bid_collections_get_real" :
                type == g->i1 ? "bid_collections_get_bool" : "bid_collections_get_str";
            char code = type == g->num ? 'I' : type == g->real ? 'd' : type == g->i1 ? 'b' : 's';
            LLVMValueRef args[] = {snapshot, convert_integer(g, i, g->i64)};
            value = runtime_call(g, getter, code, args, 2);
        } else {
            LLVMValueRef ptr = element_address(g, array, snapshot, i);
            value = LLVMBuildLoad2(ir, type, ptr, "item");
        }
        LLVMBuildStore(ir, value, local_slot(g, item));
    }
    Generator loop = *g;
    loop.break_to = end;
    loop.continue_to = step;
    emit_stmt(&loop, stmt->body);
    jump(g, step);
    LLVMPositionBuilderAtEnd(ir, step);
    if (index) {
        if (inclusive) {
            /* Never increment the signed maximum, including on continue. */
            LLVMBasicBlockRef advance = add_block(g, "range.advance");
            LLVMValueRef last = LLVMBuildICmp(ir, LLVMIntEQ, index, limit, "last");
            LLVMBuildCondBr(ir, last, end, advance);
            LLVMPositionBuilderAtEnd(ir, advance);
        }
        LLVMValueRef next = LLVMBuildAdd(ir, index, number(g, 1), "range.next");
        LLVMBasicBlockRef from = LLVMGetInsertBlock(ir);
        LLVMAddIncoming(index, &next, &from, 1);
    } else if (remaining) {
        LLVMValueRef value = LLVMBuildLoad2(ir, g->num, remaining, "count");
        LLVMBuildStore(ir, LLVMBuildSub(ir, value, number(g, 1), "decrement"), remaining);
    } else if (stmt->step) {
        emit_expr(g, stmt->step);
    }
    LLVMBuildBr(ir, test);
    LLVMPositionBuilderAtEnd(ir, end);
}

static void emit_switch(Generator *g, Stmt *stmt) {
    LLVMValueRef key = emit_expr(g, stmt->expr);
    LLVMBasicBlockRef end = add_block(g, "switch.end");
    LLVMBasicBlockRef fallback = end;
    unsigned count = 0;
    for (Stmt *s = stmt->body; s; s = s->next) {
        if (s->expr) count++;
        else fallback = add_block(g, "default");
    }
    LLVMValueRef dispatch = LLVMBuildSwitch(g->builder, key, fallback, count);
    Generator sw = *g;
    sw.break_to = end;
    for (Stmt *s = stmt->body; s; s = s->next) {
        LLVMBasicBlockRef block = s->expr ? add_block(g, "case") : fallback;
        if (s->expr) LLVMAddCase(dispatch, number(g, s->expr->integer), block);
        jump(g, block); /* Fall through from the previous label unless terminated. */
        LLVMPositionBuilderAtEnd(g->builder, block);
        emit_stmt(&sw, s);
    }
    jump(g, end);
    LLVMPositionBuilderAtEnd(g->builder, end);
}

static void emit_return(Generator *g, LLVMValueRef value) {
    for (Symbol *s = g->fn->collections; s; s = s->local_next) {
        if (!s->local_collection) continue;
        LLVMValueRef list = LLVMBuildLoad2(g->builder, g->ptr, g->slots[s->index], "local.collection");
        call_external(g, "bid_drop_collection", g->nothing, &list, 1, 1, false);
    }
    if (g->fn == g->program->entry) {
        if (g->program->runtime) call_external(g, "bid_finish", g->nothing, NULL, 0, 0, false);
        LLVMValueRef status = g->fn->result == &type_void || !value ? LLVMConstNull(g->i32)
                                                                  : convert_integer(g, value, g->i32);
        LLVMBuildRet(g->builder, status);
    } else if (g->fn->result == &type_void) {
        LLVMBuildRetVoid(g->builder);
    } else if (value) {
        LLVMBuildRet(g->builder, value);
    } else {
        /* A merge block after two returning branches has no predecessors. */
        LLVMBuildUnreachable(g->builder);
    }
}

/* Lower tail positions directly. Evaluate all arguments before installing
   any of the new values, including when an argument itself branches. */
static void emit_tail_return(Generator *g, Expr *expr) {
    if (expr && expr->kind == EX_CONDITIONAL) {
        LLVMValueRef condition = emit_expr(g, expr->left);
        LLVMBasicBlockRef yes = add_block(g, "tail.then");
        LLVMBasicBlockRef no = add_block(g, "tail.else");
        LLVMBuildCondBr(g->builder, condition, yes, no);
        LLVMPositionBuilderAtEnd(g->builder, yes);
        emit_tail_return(g, expr->right);
        LLVMPositionBuilderAtEnd(g->builder, no);
        emit_tail_return(g, expr->alternative);
    } else if (expr && expr->kind == EX_CALL && expr->target == g->fn &&
               (expr->builtin == BUILTIN_NONE || expr->builtin == BUILTIN_INVOKE)) {
        LLVMValueRef *args = allocate(g->program->source, expr->count * sizeof(*args));
        unsigned i = 0;
        for (Expr *arg = expr->right; arg; arg = arg->next) args[i++] = emit_expr(g, arg);
        LLVMBasicBlockRef from = LLVMGetInsertBlock(g->builder);
        for (i = 0; i < expr->count; i++) LLVMAddIncoming(g->tail_params[i], &args[i], &from, 1);
        LLVMBuildBr(g->builder, g->tail_loop);
    } else {
        LLVMValueRef value = expr ? emit_expr(g, expr) : NULL;
        if (value && g->fn->result == &type_double) value = emit_cast(g, value, &type_double);
        emit_return(g, value);
    }
}

static void emit_stmt(Generator *g, Stmt *stmt) {
    switch (stmt->kind) {
        case ST_SWITCH:
            emit_switch(g, stmt);
            break;
        case ST_CASE:
        case ST_BLOCK:
            for (Stmt *s = stmt->body; s && !terminated(g); s = s->next) {
                emit_stmt(g, s);
            }
            break;
        case ST_VAR: {
            Symbol *symbol = stmt->symbol;
            if (symbol->local_collection) {
                call_external(g, "bid_local_collection", g->ptr, &g->slots[symbol->index], 1, 1, false);
            } else if (!is_module(symbol->type)) {
                LLVMValueRef value = emit_expr(g, stmt->expr);
                LLVMValueRef slot = local_slot(g, symbol);
                LLVMBuildStore(g->builder, value, slot);
            }
            break;
        }
        case ST_EXPR:
            emit_expr(g, stmt->expr);
            break;
        case ST_EVAL: {
            Type *type = stmt->expr->type;
            const char *fmt = type == &type_num ? (g->num == g->i32 ? "%d\n" : "%lld\n") :
                              type == &type_byte ? "%d\n" : type == &type_double ? "%.15g\n" : "%s\n";
            LLVMValueRef value = emit_expr(g, stmt->expr);
            LLVMValueRef args[] = {string(g, fmt), printable(g, type, value)};
            call_external(g, "printf", g->i32, args, 2, 1, true);
            break;
        }
        case ST_YIELD:
        case ST_RETURN:
            if (g->tail_loop) emit_tail_return(g, stmt->expr);
            else emit_return(g, stmt->expr ? emit_expr(g, stmt->expr) : NULL);
            break;
        case ST_IF:
            emit_if(g, stmt);
            break;
        case ST_REPEAT:
        case ST_RANGE:
        case ST_LOOP:
        case ST_DO:
            emit_loop(g, stmt);
            break;
        case ST_BREAK:
            LLVMBuildBr(g->builder, g->break_to);
            break;
        case ST_CONTINUE:
            LLVMBuildBr(g->builder, g->continue_to);
            break;
        case ST_DEFINE:
        case ST_IMPLEMENT:
        case ST_FUNCTION:
            break;
    }
}

static bool has_self(Function *fn) {
    return fn->owner && !fn->decl->is_static;
}

static bool has_environment(Function *fn) {
    return fn->decl->is_lambda && fn->decl->callable_type->field_count;
}

static const char *internal_name(Generator *g, Stmt *decl, Type *owner) {
    Source *source = g->program->source;
    const char *name = decl->token.text;
    const char *scope = owner ? owner->name :
        (decl->module->source == source ? NULL : decl->module->name);
    if (!scope) return join(source, "bid.", name);
    return join(source, join(source, "bid.", scope), join(source, ".", name));
}

static void function_attribute(Generator *g, LLVMValueRef fn, const char *name) {
    unsigned id = LLVMGetEnumAttributeKindForName(name, strlen(name));
    LLVMAttributeRef attribute = LLVMCreateEnumAttribute(g->context, id, 0);
    LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex, attribute);
}

static void declare_function(Generator *g, Function *fn) {
    LLVMTypeRef *args = allocate(g->program->source, (fn->decl->arity + 3) * sizeof(*args));
    unsigned count = 0;
    if (has_self(fn)) {
        args[count++] = g->ptr;
    } else if (has_environment(fn)) {
        args[count++] = llvm_type(g, fn->decl->callable_type);
    }
    for (unsigned i = 0; i < fn->decl->arity; i++) {
        args[count++] = llvm_type(g, fn->params[i]->type);
    }
    bool entry = fn == g->program->entry;
    if (!entry && g->program->guard_recursion) {
        args[count++] = g->i32;
        args[count++] = g->i64;
    }
    if (entry && g->program->runtime) {
        args[count++] = g->i32;
        args[count++] = g->ptr;
    }
    LLVMTypeRef result = entry ? g->i32 : llvm_type(g, fn->result);
    LLVMTypeRef type = LLVMFunctionType(result, args, count, 0);
    const char *entry_name = g->program->source->compilation->target == TARGET_WASM32
                                 ? "__main_void" : "main";
    const char *name = entry ? entry_name : internal_name(g, fn->decl, fn->owner);
    LLVMValueRef value = LLVMAddFunction(g->module, name, type);
    if (entry && g->program->native_decls) {
        LLVMAttributeRef native = LLVMCreateStringAttribute(g->context, "bid.native", 10, "", 0);
        LLVMAddAttributeAtIndex(value, LLVMAttributeFunctionIndex, native);
    }
    char level = fn->decl->optimization;
    if (level) {
        LLVMAttributeRef attr = LLVMCreateStringAttribute(g->context, "bid.opt", 7, &level, 1);
        LLVMAddAttributeAtIndex(value, LLVMAttributeFunctionIndex, attr);
    }
    unsigned hints = fn->decl->attributes;
    if (hints & ATTR_INLINE) function_attribute(g, value, "inlinehint");
    if ((hints & ATTR_NO_INLINE) || level == '0') function_attribute(g, value, "noinline");
    if (hints & ATTR_HOT) function_attribute(g, value, "hot");
    if (hints & ATTR_COLD) function_attribute(g, value, "cold");
    if (level == '0') function_attribute(g, value, "optnone");
    if (level == 's' || level == 'z') function_attribute(g, value, "optsize");
    if (level == 'z') function_attribute(g, value, "minsize");
    g->functions[fn->index] = value;
}

/* Keep the recursion guard's hidden state out of the public C ABI. */
static void emit_export(Generator *g, Function *fn) {
    Source *source = g->program->source;
    unsigned count = fn->decl->arity;
    LLVMTypeRef *types = allocate(source, count * sizeof(*types));
    for (unsigned i = 0; i < count; i++) types[i] = g->num;
    LLVMTypeRef signature = LLVMFunctionType(llvm_type(g, fn->result), types, count, false);
    const char *name = fn->decl->token.text;
    g->current = LLVMAddFunction(g->module, name, signature);
    if (source->compilation->target == TARGET_WINDOWS_X64) {
        LLVMSetDLLStorageClass(g->current, LLVMDLLExportStorageClass);
    } else if (source->compilation->target == TARGET_WASM32) {
        const char key[] = "wasm-export-name";
        LLVMAttributeRef attr = LLVMCreateStringAttribute(g->context, key, sizeof(key) - 1,
                                                          name, (unsigned)strlen(name));
        LLVMAddAttributeAtIndex(g->current, LLVMAttributeFunctionIndex, attr);
    }
    LLVMPositionBuilderAtEnd(g->builder, add_block(g, "entry"));
    LLVMValueRef *args = allocate(source, (count + 2) * sizeof(*args));
    LLVMGetParams(g->current, args);
    if (g->program->guard_recursion) {
        args[count++] = LLVMConstNull(g->i32);
        args[count++] = frame_address(g);
    }
    LLVMValueRef scope = NULL;
    if (g->program->runtime) {
        scope = call_external(g, "bid_library_enter", g->ptr, NULL, 0, 0, false);
    }
    LLVMValueRef target = g->functions[fn->index];
    LLVMValueRef result = LLVMBuildCall2(g->builder, LLVMGlobalGetValueType(target), target, args, count, "");
    if (scope) call_external(g, "bid_library_leave", g->nothing, &scope, 1, 1, false);
    if (fn->result == &type_void) LLVMBuildRetVoid(g->builder);
    else LLVMBuildRet(g->builder, result);
}

/* Check recursive entries and interface targets. Ordinary helpers only
   forward the caller's origin and increment the logical call count. */
static void guard_stack(Generator *g, LLVMValueRef depth) {
    LLVMValueRef frame = frame_address(g);
    LLVMValueRef limit = LLVMConstInt(g->i32, 4096, false);
    TargetPlatform target = g->program->source->compilation->target;
    unsigned bytes = target == TARGET_WINDOWS_X64 || target == TARGET_WASM32 ? 256 * 1024 : 1024 * 1024;
    LLVMValueRef delta = LLVMBuildSub(g->builder, g->stack_origin, frame, "stack.delta");
    /* Unsigned range test for -bytes <= delta <= bytes. */
    LLVMValueRef biased = LLVMBuildAdd(g->builder, delta, LLVMConstInt(g->i64, bytes, false), "span");
    LLVMValueRef large = LLVMBuildICmp(g->builder, LLVMIntUGT, biased,
                                        LLVMConstInt(g->i64, 2 * bytes, false), "large.stack");
    LLVMValueRef deep = LLVMBuildICmp(g->builder, LLVMIntUGE, depth, limit, "too.deep");
    runtime_guard(g, LLVMBuildOr(g->builder, large, deep, "limit"),
                  "bid: recursion depth limit exceeded\n");
}

static void emit_function(Generator *g, Function *fn) {
    g->fn = fn;
    g->current = g->functions[fn->index];
    g->owner = fn->owner;
    g->self = has_self(fn) ? LLVMGetParam(g->current, 0) : NULL;
    LLVMPositionBuilderAtEnd(g->builder, add_block(g, "entry"));
    g->tail_loop = NULL;
    g->depth = NULL;
    if (g->program->guard_recursion) {
        if (fn == g->program->entry) {
            g->depth = LLVMConstNull(g->i32);
            g->stack_origin = frame_address(g);
        } else {
            unsigned count = LLVMCountParams(g->current);
            LLVMValueRef depth = LLVMGetParam(g->current, count - 2);
            g->stack_origin = LLVMGetParam(g->current, count - 1);
            if (fn->check_stack) guard_stack(g, depth);
            g->depth = LLVMBuildAdd(g->builder, depth, LLVMConstInt(g->i32, 1, false), "depth");
        }
    }
    if (has_environment(fn)) {
        LLVMValueRef env = LLVMGetParam(g->current, 0);
        g->environment = stack_slot(g, LLVMTypeOf(env), "env");
        LLVMBuildStore(g->builder, env, g->environment);
    }
    for (Symbol *s = fn->collections; s; s = s->local_next) {
        if (s->local_collection) {
            LLVMBuildStore(g->builder, LLVMConstNull(g->ptr), local_slot(g, s));
        }
    }
    unsigned offset = has_self(fn) || has_environment(fn);
    if (fn->tail_call) {
        LLVMBasicBlockRef from = LLVMGetInsertBlock(g->builder);
        g->tail_loop = add_block(g, "tail.loop");
        LLVMBuildBr(g->builder, g->tail_loop);
        LLVMPositionBuilderAtEnd(g->builder, g->tail_loop);
        g->tail_params = allocate(g->program->source, fn->decl->arity * sizeof(*g->tail_params));
        for (unsigned i = 0; i < fn->decl->arity; i++) {
            LLVMValueRef value = LLVMGetParam(g->current, i + offset);
            g->tail_params[i] = LLVMBuildPhi(g->builder, LLVMTypeOf(value), "tail.arg");
            LLVMAddIncoming(g->tail_params[i], &value, &from, 1);
        }
    }
    for (unsigned i = 0; i < fn->decl->arity; i++) {
        Symbol *param = fn->params[i];
        LLVMValueRef slot = local_slot(g, param);
        LLVMValueRef value = fn->tail_call ? g->tail_params[i] : LLVMGetParam(g->current, i + offset);
        LLVMBuildStore(g->builder, value, slot);
    }
    if (fn == g->program->entry) {
        if (g->program->runtime) {
            LLVMValueRef args[] = {LLVMGetParam(g->current, 0), LLVMGetParam(g->current, 1)};
            call_external(g, "bid_start", g->nothing, args, 2, 2, false);
        }
        for (Module *m = g->program->modules; m; m = m->next) {
            for (Stmt *s = m->roots; s; s = s->next) {
                if (s->kind == ST_VAR && !is_module(s->symbol->type)) {
                    LLVMValueRef value = emit_expr(g, s->expr);
                    LLVMBuildStore(g->builder, value, g->slots[s->symbol->index]);
                }
            }
        }
    }
    emit_stmt(g, fn->body);
    if (!terminated(g)) {
        emit_return(g, NULL);
    }
}

/* Object construction can inline another module's field initializers, and
   closures and callable parameters carry declaration identities. Until the
   fragment manifest represents those dependencies, compile them together. */
static bool separable(Program *program) {
    if (!program->modules->next || program->objects || program->dispatches) return false;
    for (Module *m = program->modules; m; m = m->next) {
        for (Symbol *s = m->globals; s; s = s->next) {
            if (s->type->callable || s->type->decl || s->boxed) return false;
        }
    }
    for (Function *f = program->functions; f; f = f->next) {
        if (f->owner || f->decl->is_lambda || f->result->callable || f->result->decl) return false;
        for (unsigned i = 0; i < f->decl->arity; i++) {
            Type *type = f->params[i]->type;
            if (type->callable || type->decl || f->params[i]->boxed) return false;
        }
    }
    return true;
}

/* Clone the common declarations before emitting any bodies. Each fragment
   defines only its own reachable specializations. LLVM consumes the source
   module on every link, so the scratch generator holds no persistent values. */
static LLVMModuleRef emit_imports(Generator *g, NativePart **parts) {
    Program *program = g->program;
    LLVMModuleRef imports = LLVMModuleCreateWithNameInContext("imports", g->context);
    Generator part = *g;
    part.functions = allocate(program->source, program->function_count * sizeof(LLVMValueRef));
    part.slots = allocate(program->source, program->symbol_count * sizeof(LLVMValueRef));
    for (Module *m = program->modules; m; m = m->next) {
        if (m->source == program->source) continue;
        Function *first = program->functions;
        while (first && first->decl->module != m) first = first->next;
        if (!first) continue;
        NativePart *object = NULL;
        if (parts) {
            object = allocate(program->source, sizeof(*object));
            object->owner = m;
            *parts = object;
            parts = &object->next;
            object->bytes = cache_read_part(program, m);
            if (object->bytes) continue;
        }
        part.module = program->cache ? cache_read_ir(program, m, g->context) : NULL;
        if (!part.module) {
            part.module = LLVMCloneModule(g->module);
            for (unsigned i = 0; i < program->function_count; i++) {
                part.functions[i] = LLVMGetNamedFunction(part.module, LLVMGetValueName(g->functions[i]));
            }
            for (unsigned i = 0; i < program->symbol_count; i++) {
                if (g->slots[i]) part.slots[i] = LLVMGetNamedGlobal(part.module, LLVMGetValueName(g->slots[i]));
            }
            for (Function *f = first; f; f = f->next) {
                if (f->decl->module == m) emit_function(&part, f);
            }
            LLVMClearInsertionPosition(g->builder);
            LLVMClearInsertionPosition(g->allocas);
            if (program->cache) cache_write_ir(program, m, part.module);
        }
        if (object) {
            object->ir = part.module;
        } else if (LLVMLinkModules2(imports, part.module)) {
            LLVMDisposeModule(imports);
            return NULL;
        }
    }
    return imports;
}

LLVMModuleRef generate_ir(Program *program, LLVMContextRef context, NativePart **parts) {
    Source *source = program->source;
    Generator g = {
        .program = program, .context = context,
        .module = LLVMModuleCreateWithNameInContext("bid", context),
        .builder = LLVMCreateBuilderInContext(context),
        .allocas = LLVMCreateBuilderInContext(context),
        .i1 = LLVMInt1TypeInContext(context), .i32 = LLVMInt32TypeInContext(context),
        .i64 = LLVMInt64TypeInContext(context),
        .num = source->compilation->wide ? LLVMInt64TypeInContext(context) : LLVMInt32TypeInContext(context),
        .ptr = LLVMPointerTypeInContext(context, 0), .real = LLVMDoubleTypeInContext(context),
        .nothing = LLVMVoidTypeInContext(context),
        .objects = allocate(source, program->object_count * sizeof(LLVMTypeRef)),
        .functions = allocate(source, program->function_count * sizeof(LLVMValueRef)),
        .slots = allocate(source, program->symbol_count * sizeof(LLVMValueRef))
    };
    LLVMSetSourceFileName(g.module, source->path, strlen(source->path));
    for (Type *obj = program->objects; obj; obj = obj->next) {
        g.objects[obj->index] = LLVMStructCreateNamed(context, obj->name);
    }
    for (Type *obj = program->objects; obj; obj = obj->next) {
        if (obj->decl && obj->decl->is_interface) {
            LLVMTypeRef layout[] = {g.i32, g.ptr};
            LLVMStructSetBody(g.objects[obj->index], layout, 2, false);
            continue;
        }
        LLVMTypeRef *fields = allocate(source, obj->field_count * sizeof(*fields));
        for (Symbol *s = obj->callable ? obj->captures : obj->fields; s; s = s->next) {
            if (s->field_owner && !primary_base(obj, s->field_owner)) continue;
            if (!is_module(s->type) && !s->constant) {
                fields[s->index] = s->by_reference ? g.ptr : llvm_type(&g, s->type);
            }
        }
        for (Type *t = obj; t; t = t->base) {
            for (Parent *p = t->additional; p; p = p->next) {
                fields[p->index] = llvm_type(&g, p->type);
            }
        }
        LLVMStructSetBody(g.objects[obj->index], fields, obj->field_count, 0);
    }
    for (Module *m = program->modules; m; m = m->next) {
        for (Stmt *s = m->roots; s; s = s->next) {
            if (s->kind != ST_VAR || is_module(s->symbol->type) || s->symbol->constant) continue;
            LLVMTypeRef type = llvm_type(&g, s->symbol->type);
            LLVMValueRef global = LLVMAddGlobal(g.module, type, internal_name(&g, s, NULL));
            g.slots[s->symbol->index] = global;
        }
    }
    for (Function *f = program->functions; f; f = f->next) {
        declare_function(&g, f);
    }
    LLVMModuleRef imports = separable(program) ? emit_imports(&g, parts) : NULL;
    for (LLVMValueRef v = LLVMGetFirstGlobal(g.module); v; v = LLVMGetNextGlobal(v)) {
        LLVMSetInitializer(v, LLVMConstNull(LLVMGlobalGetValueType(v)));
    }
    for (Function *f = program->functions; f; f = f->next) {
        if (!imports || f->decl->module->source == source) emit_function(&g, f);
        if (f->exported) emit_export(&g, f);
    }
    LLVMDisposeBuilder(g.allocas);
    LLVMDisposeBuilder(g.builder);
    if (parts && imports) {
        /* External linkage is required across native translation units. */
        LLVMDisposeModule(imports);
        return g.module;
    }
    if (imports && LLVMLinkModules2(g.module, imports)) {
        LLVMDisposeModule(g.module);
        return NULL;
    }
    for (LLVMValueRef v = LLVMGetFirstGlobal(g.module); v; v = LLVMGetNextGlobal(v)) {
        if (!strncmp(LLVMGetValueName(v), "bid.", 4)) LLVMSetLinkage(v, LLVMInternalLinkage);
    }
    for (LLVMValueRef f = LLVMGetFirstFunction(g.module); f; f = LLVMGetNextFunction(f)) {
        if (!strncmp(LLVMGetValueName(f), "bid.", 4)) LLVMSetLinkage(f, LLVMInternalLinkage);
    }
    return g.module;
}
