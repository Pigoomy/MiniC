/**
 * MiniC AST -> 规范化 TTAC 降低（Lowering）实现
 *
 * 严格遵循 TTAC v0.27 第 3-13 章与 MiniC v0.7 求值顺序：
 *   - 模块级对象与函数符号共享 @name 命名空间，冲突全局对象确定性改编为 @global.<name>；
 *   - 标量形参统一局部对象化（local &p : T + entry 块 store），数组形参保持 %arg.a:addr<T>；
 *   - 赋值先固定左侧目标位置，再求值右侧表达式；复合左值在 ++/-- 中只求值一次地址；
 *   - 函数调用从左到右求值全部实参后，再发出连续的 param.1..param.N 与紧邻的 call；
 *   - && 与 || 在条件上下文采用分支模式短路跳转，在值上下文写入 &logic.N 局部槽位并汇合读取；
 *   - $ 访问统一降低为 volatile_load16 / volatile_store16，不降级为普通 load/store。
 */
#include "ttac_lower.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct LoopTargets {
    const char *cond_label;
    const char *end_label;
    struct LoopTargets *outer;
} LoopTargets;

typedef struct LoweringState {
    TtacContext *ctx;
    const AstContext *ast;
    const NameResolutionContext *names;
    const StaticAnalysisContext *analysis;
    TtacModule *module;
    const char **symbol_names;     /* 按 NameSymbol.id 索引模块/局部 TTAC 名称 */
    TtacOperand *param_operands;   /* 按 NameSymbol.id 索引当前函数形参值 %arg.* */
    size_t symbol_count;
    TtacFunction *func;
    TtacBlock *block;              /* 当前活动且尚未终结的基本块；已终结时为 NULL */
    LoopTargets *loop_stack;
} LoweringState;

/* ---------- 内部字符串与发射辅助 ---------- */
static const char *lower_printf(LoweringState *state, const char *format, ...)
{
    va_list args;
    va_list copy;
    int length;
    char *buffer;

    va_start(args, format);
    va_copy(copy, args);
    length = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (length < 0) {
        va_end(copy);
        state->ctx->failed = true;
        return NULL;
    }
    buffer = ast_context_alloc(&state->ctx->storage, (size_t)length + 1);
    if (buffer == NULL) {
        va_end(copy);
        state->ctx->failed = true;
        return NULL;
    }
    if (vsnprintf(buffer, (size_t)length + 1, format, copy) != length) {
        va_end(copy);
        state->ctx->failed = true;
        return NULL;
    }
    va_end(copy);
    return buffer;
}

static const AstNode *unwrap_parens(const AstNode *node)
{
    while (node != NULL && node->kind == AST_PAREN_EXPR) {
        node = ((const AstParenExpr *)node)->expression;
    }
    return node;
}

static bool emit_inst(LoweringState *state, const TtacInst *proto)
{
    if (state->ctx->failed || state->block == NULL) return false;
    return ttac_block_append_inst(state->ctx, state->block, proto) != NULL;
}

static TtacOperand emit_unary_op(LoweringState *state, TtacOpcode opcode,
                                 TtacType op_type, TtacType res_type,
                                 TtacOperand src, SourceSpan span)
{
    TtacOperand dst = ttac_function_new_temp(state->ctx, state->func, res_type);
    TtacInst inst;
    if (state->ctx->failed) return ttac_operand_none();
    memset(&inst, 0, sizeof(inst));
    inst.opcode = opcode;
    inst.op_type = op_type;
    inst.result = dst;
    inst.operands[0] = src;
    inst.operand_count = 1;
    inst.span = span;
    if (!emit_inst(state, &inst)) return ttac_operand_none();
    return dst;
}

static TtacOperand emit_conversion(LoweringState *state, TtacOpcode opcode,
                                   TtacType src_type, TtacType dst_type,
                                   TtacOperand src, SourceSpan span)
{
    TtacOperand dst = ttac_function_new_temp(state->ctx, state->func, dst_type);
    TtacInst inst;
    if (state->ctx->failed) return ttac_operand_none();
    memset(&inst, 0, sizeof(inst));
    inst.opcode = opcode;
    inst.src_type = src_type;
    inst.op_type = dst_type;
    inst.result = dst;
    inst.operands[0] = src;
    inst.operand_count = 1;
    inst.span = span;
    if (!emit_inst(state, &inst)) return ttac_operand_none();
    return dst;
}

static TtacOperand emit_binary_op(LoweringState *state, TtacOpcode opcode,
                                  TtacType op_type, TtacType res_type,
                                  TtacOperand lhs, TtacOperand rhs,
                                  SourceSpan span)
{
    TtacOperand dst = ttac_function_new_temp(state->ctx, state->func, res_type);
    TtacInst inst;
    if (state->ctx->failed) return ttac_operand_none();
    memset(&inst, 0, sizeof(inst));
    inst.opcode = opcode;
    inst.op_type = op_type;
    inst.result = dst;
    inst.operands[0] = lhs;
    inst.operands[1] = rhs;
    inst.operand_count = 2;
    inst.span = span;
    if (!emit_inst(state, &inst)) return ttac_operand_none();
    return dst;
}

static TtacOperand emit_icmp(LoweringState *state, TtacCmpPred pred,
                             TtacOperand lhs, TtacOperand rhs, SourceSpan span)
{
    TtacOperand dst = ttac_function_new_temp(state->ctx, state->func, ttac_type_i1());
    TtacInst inst;
    if (state->ctx->failed) return ttac_operand_none();
    memset(&inst, 0, sizeof(inst));
    inst.opcode = TTAC_OP_ICMP;
    inst.cmp_pred = pred;
    inst.op_type = ttac_type_i32();
    inst.result = dst;
    inst.operands[0] = lhs;
    inst.operands[1] = rhs;
    inst.operand_count = 2;
    inst.span = span;
    if (!emit_inst(state, &inst)) return ttac_operand_none();
    return dst;
}

static TtacOperand emit_load(LoweringState *state, TtacType elem_type,
                             TtacOperand addr, SourceSpan span)
{
    return emit_unary_op(state, TTAC_OP_LOAD, elem_type, elem_type, addr, span);
}

static bool emit_store(LoweringState *state, TtacType elem_type,
                       TtacOperand value, TtacOperand addr, SourceSpan span)
{
    TtacInst inst;
    memset(&inst, 0, sizeof(inst));
    inst.opcode = TTAC_OP_STORE;
    inst.op_type = elem_type;
    inst.result = ttac_operand_none();
    inst.operands[0] = value;
    inst.operands[1] = addr;
    inst.operand_count = 2;
    inst.span = span;
    return emit_inst(state, &inst);
}

static bool emit_jmp(LoweringState *state, const char *target_label, SourceSpan span)
{
    TtacInst inst;
    memset(&inst, 0, sizeof(inst));
    inst.opcode = TTAC_OP_JMP;
    inst.result = ttac_operand_none();
    inst.operands[0] = ttac_operand_label(target_label);
    inst.operand_count = 1;
    inst.span = span;
    if (!emit_inst(state, &inst)) return false;
    state->block = NULL;
    return true;
}

static bool emit_br(LoweringState *state, TtacOperand cond_i1,
                    const char *true_label, const char *false_label,
                    SourceSpan span)
{
    TtacInst inst;
    memset(&inst, 0, sizeof(inst));
    inst.opcode = TTAC_OP_BR;
    inst.result = ttac_operand_none();
    inst.operands[0] = cond_i1;
    inst.operands[1] = ttac_operand_label(true_label);
    inst.operands[2] = ttac_operand_label(false_label);
    inst.operand_count = 3;
    inst.span = span;
    if (!emit_inst(state, &inst)) return false;
    state->block = NULL;
    return true;
}

static bool emit_ret(LoweringState *state, TtacType ret_type,
                     TtacOperand val, SourceSpan span)
{
    TtacInst inst;
    memset(&inst, 0, sizeof(inst));
    if (ret_type.kind == TTAC_TYPE_VOID) {
        inst.opcode = TTAC_OP_RETVOID;
        inst.result = ttac_operand_none();
        inst.operand_count = 0;
    } else {
        inst.opcode = TTAC_OP_RET;
        inst.op_type = ret_type;
        inst.result = ttac_operand_none();
        inst.operands[0] = val;
        inst.operand_count = 1;
    }
    inst.span = span;
    if (!emit_inst(state, &inst)) return false;
    state->block = NULL;
    return true;
}

static TtacOperand promote_to_i32(LoweringState *state, TtacOperand val, SourceSpan span)
{
    if (val.type.kind == TTAC_TYPE_I32) return val;
    if (val.type.kind == TTAC_TYPE_I8 || val.type.kind == TTAC_TYPE_I16) {
        return emit_conversion(state, TTAC_OP_SEXT, val.type, ttac_type_i32(), val, span);
    }
    if (val.type.kind == TTAC_TYPE_I1) {
        return emit_conversion(state, TTAC_OP_ZEXT, ttac_type_i1(), ttac_type_i32(), val, span);
    }
    state->ctx->failed = true;
    return ttac_operand_none();
}

static TtacOperand narrow_from_i32(LoweringState *state, TtacOperand val32,
                                   TtacType dst_type, SourceSpan span)
{
    if (dst_type.kind == TTAC_TYPE_I32) return val32;
    if (dst_type.kind == TTAC_TYPE_I8 || dst_type.kind == TTAC_TYPE_I16) {
        return emit_conversion(state, TTAC_OP_TRUNC, ttac_type_i32(), dst_type, val32, span);
    }
    state->ctx->failed = true;
    return ttac_operand_none();
}

/* ---------- 前向声明 ---------- */
static TtacOperand lower_rvalue(LoweringState *state, const AstNode *expr);
static bool lower_branch(LoweringState *state, const AstNode *expr,
                         const char *true_label, const char *false_label);
static bool lower_stmt(LoweringState *state, const AstNode *stmt);

/* ---------- 对象地址与 MMIO 地址降低 ---------- */
static TtacType symbol_object_type(LoweringState *state, const NameSymbol *symbol)
{
    TtacType elem = ttac_type_from_ast(symbol->type);
    if (!symbol->is_array) return elem;
    {
        const StaticNodeInfo *info = static_node_info(state->analysis, symbol->declaration);
        uint32_t len = info != NULL ? info->array_length : 0;
        return ttac_type_array(elem.kind, len);
    }
}

static TtacOperand scalar_symbol_address(LoweringState *state, const NameSymbol *symbol)
{
    TtacType elem = ttac_type_from_ast(symbol->type);
    if (symbol->storage == NAME_GLOBAL) {
        return ttac_operand_global_addr(state->symbol_names[symbol->id], elem);
    }
    return ttac_operand_local_addr(state->symbol_names[symbol->id], elem);
}

static TtacOperand array_symbol_base_address(LoweringState *state, const NameSymbol *symbol)
{
    if (symbol->storage == NAME_PARAMETER) {
        return state->param_operands[symbol->id];
    }
    {
        TtacType arr_type = symbol_object_type(state, symbol);
        if (symbol->storage == NAME_GLOBAL) {
            return ttac_operand_global_addr(state->symbol_names[symbol->id], arr_type);
        }
        return ttac_operand_local_addr(state->symbol_names[symbol->id], arr_type);
    }
}

static bool lower_lvalue_addr(LoweringState *state, const AstNode *target,
                              TtacOperand *addr_out, TtacType *elem_type_out)
{
    const AstNode *unwrapped = unwrap_parens(target);
    const NameBinding *binding;
    const NameSymbol *symbol;

    if (unwrapped == NULL) return false;
    binding = name_binding_find(state->names, unwrapped);
    if (binding == NULL || binding->symbol == NULL) return false;
    symbol = binding->symbol;

    if (unwrapped->kind == AST_NAME_EXPR) {
        *elem_type_out = ttac_type_from_ast(symbol->type);
        *addr_out = scalar_symbol_address(state, symbol);
        return !state->ctx->failed;
    }

    if (unwrapped->kind == AST_ARRAY_SUBSCRIPT_EXPR) {
        const AstArraySubscriptExpr *sub = (const AstArraySubscriptExpr *)unwrapped;
        TtacType elem_type = ttac_type_from_ast(symbol->type);
        TtacOperand base_addr = array_symbol_base_address(state, symbol);
        TtacOperand idx_val = lower_rvalue(state, sub->index);
        TtacOperand elem_addr;
        if (state->ctx->failed || idx_val.kind == TTAC_OPERAND_NONE) return false;
        elem_addr = emit_binary_op(state, TTAC_OP_INDEXADDR, elem_type,
                                   ttac_type_addr(elem_type), base_addr, idx_val,
                                   unwrapped->span);
        if (state->ctx->failed || elem_addr.kind == TTAC_OPERAND_NONE) return false;
        *elem_type_out = elem_type;
        *addr_out = elem_addr;
        return true;
    }

    return false;
}

static TtacOperand lower_mmio_address(LoweringState *state, const AstMmioAddress *address)
{
    const StaticNodeInfo *info = static_node_info(state->analysis, (const AstNode *)address);
    const NameBinding *binding;

    if (info == NULL) {
        state->ctx->failed = true;
        return ttac_operand_none();
    }
    if (info->address_known) {
        return ttac_operand_const_bits(ttac_type_i32(), info->address_bits);
    }
    binding = name_binding_find(state->names, (const AstNode *)address);
    if (binding == NULL || binding->symbol == NULL) {
        state->ctx->failed = true;
        return ttac_operand_none();
    }
    return emit_load(state, ttac_type_i32(),
                     scalar_symbol_address(state, binding->symbol),
                     address->base.span);
}

/* ---------- 函数调用降低 ---------- */
static TtacOperand lower_call_expr(LoweringState *state, const AstCallExpr *call,
                                   bool promote_result)
{
    const NameBinding *binding = name_binding_find(state->names, (const AstNode *)call);
    const NameSymbol *callee;
    size_t argc;
    TtacOperand *arg_vals = NULL;
    TtacType *arg_types = NULL;
    const AstNodeListItem *arg_item;
    const AstNodeListItem *param_item;
    size_t idx = 0;
    TtacType ret_type;
    TtacInst call_inst;
    TtacOperand call_res = ttac_operand_none();

    if (binding == NULL || binding->symbol == NULL) {
        state->ctx->failed = true;
        return ttac_operand_none();
    }
    callee = binding->symbol;
    argc = call->arguments->count;
    if (argc > 0) {
        arg_vals = calloc(argc, sizeof(*arg_vals));
        arg_types = calloc(argc, sizeof(*arg_types));
        if (arg_vals == NULL || arg_types == NULL) {
            free(arg_vals);
            free(arg_types);
            state->ctx->failed = true;
            return ttac_operand_none();
        }
    }

    /* 第一步：按从左到右顺序完整计算全部实参，避免嵌套调用穿插 param 序列。 */
    arg_item = call->arguments->head;
    param_item = callee->parameters->head;
    while (arg_item != NULL && param_item != NULL) {
        const AstParamDecl *formal = (const AstParamDecl *)param_item->node;
        TtacType elem_type = ttac_type_from_ast(formal->type);

        if (formal->parameter_kind == AST_PARAM_ARRAY) {
            const AstNode *arr_node = unwrap_parens(arg_item->node);
            const NameBinding *arr_bind = name_binding_find(state->names, arr_node);
            const NameSymbol *arr_sym = arr_bind != NULL ? arr_bind->symbol : NULL;
            if (arr_sym == NULL) {
                state->ctx->failed = true;
                goto fail;
            }
            arg_types[idx] = ttac_type_addr(elem_type);
            if (arr_sym->storage == NAME_PARAMETER) {
                arg_vals[idx] = state->param_operands[arr_sym->id];
            } else {
                TtacOperand arr_addr = array_symbol_base_address(state, arr_sym);
                arg_vals[idx] = emit_unary_op(state, TTAC_OP_ARRAYDECAY, elem_type,
                                              arg_types[idx], arr_addr,
                                              arg_item->node->span);
                if (state->ctx->failed || arg_vals[idx].kind == TTAC_OPERAND_NONE)
                    goto fail;
            }
        } else {
            TtacOperand val32 = lower_rvalue(state, arg_item->node);
            if (state->ctx->failed || val32.kind == TTAC_OPERAND_NONE) goto fail;
            arg_types[idx] = elem_type;
            arg_vals[idx] = narrow_from_i32(state, val32, elem_type, arg_item->node->span);
            if (state->ctx->failed || arg_vals[idx].kind == TTAC_OPERAND_NONE) goto fail;
        }
        arg_item = arg_item->next;
        param_item = param_item->next;
        idx++;
    }

    /* 第二步：发出连续的 param.1 .. param.N，并紧接一条 call。 */
    for (idx = 0; idx < argc; idx++) {
        TtacInst pinst;
        memset(&pinst, 0, sizeof(pinst));
        pinst.opcode = TTAC_OP_PARAM;
        pinst.op_type = arg_types[idx];
        pinst.result = ttac_operand_none();
        pinst.operands[0] = arg_vals[idx];
        pinst.operand_count = 1;
        pinst.index_or_argc = (uint32_t)(idx + 1);
        pinst.span = call->base.span;
        if (!emit_inst(state, &pinst)) goto fail;
    }

    ret_type = ttac_type_from_ast(callee->type);
    memset(&call_inst, 0, sizeof(call_inst));
    call_inst.opcode = TTAC_OP_CALL;
    call_inst.op_type = ret_type;
    if (ret_type.kind != TTAC_TYPE_VOID) {
        call_res = ttac_function_new_temp(state->ctx, state->func, ret_type);
        if (state->ctx->failed) goto fail;
    }
    call_inst.result = call_res;
    call_inst.operands[0] = ttac_operand_func_sym(state->symbol_names[callee->id]);
    call_inst.operand_count = 1;
    call_inst.index_or_argc = (uint32_t)argc;
    call_inst.span = call->base.span;
    if (!emit_inst(state, &call_inst)) goto fail;

    free(arg_vals);
    free(arg_types);

    if (ret_type.kind != TTAC_TYPE_VOID && promote_result) {
        return promote_to_i32(state, call_res, call->base.span);
    }
    return call_res;

fail:
    free(arg_vals);
    free(arg_types);
    return ttac_operand_none();
}

/* ---------- 布尔分支模式与值模式降低 ---------- */
static bool is_comparison_op(AstBinaryOp op, TtacCmpPred *pred_out)
{
    switch (op) {
    case AST_BINARY_EQ: *pred_out = TTAC_CMP_EQ; return true;
    case AST_BINARY_NE: *pred_out = TTAC_CMP_NE; return true;
    case AST_BINARY_LT: *pred_out = TTAC_CMP_SLT; return true;
    case AST_BINARY_LE: *pred_out = TTAC_CMP_SLE; return true;
    case AST_BINARY_GT: *pred_out = TTAC_CMP_SGT; return true;
    case AST_BINARY_GE: *pred_out = TTAC_CMP_SGE; return true;
    default: return false;
    }
}

static bool lower_branch(LoweringState *state, const AstNode *expr,
                         const char *true_label, const char *false_label)
{
    const AstNode *node = unwrap_parens(expr);
    if (node == NULL || state->ctx->failed) return false;

    if (node->kind == AST_UNARY_EXPR) {
        const AstUnaryExpr *unary = (const AstUnaryExpr *)node;
        if (unary->operation == AST_UNARY_LOGICAL_NOT) {
            return lower_branch(state, unary->operand, false_label, true_label);
        }
    }

    if (node->kind == AST_BINARY_EXPR) {
        const AstBinaryExpr *binary = (const AstBinaryExpr *)node;
        TtacCmpPred pred;
        if (binary->operation == AST_BINARY_LOGICAL_AND) {
            uint32_t gid = state->func->next_label_id++;
            const char *rhs_label = ttac_function_new_label(state->ctx, state->func, "and.rhs", gid);
            if (rhs_label == NULL) return false;
            if (!lower_branch(state, binary->left, rhs_label, false_label)) return false;
            state->block = ttac_function_add_block(state->ctx, state->func, rhs_label);
            if (state->block == NULL) return false;
            return lower_branch(state, binary->right, true_label, false_label);
        }
        if (binary->operation == AST_BINARY_LOGICAL_OR) {
            uint32_t gid = state->func->next_label_id++;
            const char *rhs_label = ttac_function_new_label(state->ctx, state->func, "or.rhs", gid);
            if (rhs_label == NULL) return false;
            if (!lower_branch(state, binary->left, true_label, rhs_label)) return false;
            state->block = ttac_function_add_block(state->ctx, state->func, rhs_label);
            if (state->block == NULL) return false;
            return lower_branch(state, binary->right, true_label, false_label);
        }
        if (is_comparison_op(binary->operation, &pred)) {
            TtacOperand lhs = lower_rvalue(state, binary->left);
            TtacOperand rhs;
            TtacOperand cmp;
            if (state->ctx->failed || lhs.kind == TTAC_OPERAND_NONE) return false;
            rhs = lower_rvalue(state, binary->right);
            if (state->ctx->failed || rhs.kind == TTAC_OPERAND_NONE) return false;
            cmp = emit_icmp(state, pred, lhs, rhs, node->span);
            if (state->ctx->failed || cmp.kind == TTAC_OPERAND_NONE) return false;
            return emit_br(state, cmp, true_label, false_label, node->span);
        }
    }

    {
        TtacOperand val32 = lower_rvalue(state, node);
        TtacOperand cond;
        if (state->ctx->failed || val32.kind == TTAC_OPERAND_NONE) return false;
        cond = emit_unary_op(state, TTAC_OP_TRUTH, ttac_type_i32(), ttac_type_i1(),
                             val32, node->span);
        if (state->ctx->failed || cond.kind == TTAC_OPERAND_NONE) return false;
        return emit_br(state, cond, true_label, false_label, node->span);
    }
}

static TtacOperand lower_short_circuit_value(LoweringState *state, const AstNode *node)
{
    uint32_t lid = state->func->next_logic_id++;
    uint32_t gid = state->func->next_label_id++;
    const char *slot_name = lower_printf(state, "logic.%" PRIu32, lid);
    const char *true_label = ttac_function_new_label(state->ctx, state->func, "logic.true", gid);
    const char *false_label = ttac_function_new_label(state->ctx, state->func, "logic.false", gid);
    const char *end_label = ttac_function_new_label(state->ctx, state->func, "logic.end", gid);
    TtacOperand slot_addr;

    if (slot_name == NULL || true_label == NULL || false_label == NULL || end_label == NULL)
        return ttac_operand_none();
    if (ttac_function_add_local(state->ctx, state->func, slot_name, ttac_type_i32(),
                                false, true, node->span) == NULL)
        return ttac_operand_none();

    slot_addr = ttac_operand_local_addr(slot_name, ttac_type_i32());
    if (!lower_branch(state, node, true_label, false_label))
        return ttac_operand_none();

    state->block = ttac_function_add_block(state->ctx, state->func, true_label);
    if (state->block == NULL) return ttac_operand_none();
    if (!emit_store(state, ttac_type_i32(), ttac_operand_const(ttac_type_i32(), 1),
                    slot_addr, node->span))
        return ttac_operand_none();
    if (!emit_jmp(state, end_label, node->span))
        return ttac_operand_none();

    state->block = ttac_function_add_block(state->ctx, state->func, false_label);
    if (state->block == NULL) return ttac_operand_none();
    if (!emit_store(state, ttac_type_i32(), ttac_operand_const(ttac_type_i32(), 0),
                    slot_addr, node->span))
        return ttac_operand_none();
    if (!emit_jmp(state, end_label, node->span))
        return ttac_operand_none();

    state->block = ttac_function_add_block(state->ctx, state->func, end_label);
    if (state->block == NULL) return ttac_operand_none();
    return emit_load(state, ttac_type_i32(), slot_addr, node->span);
}

static TtacOperand lower_rvalue(LoweringState *state, const AstNode *expr)
{
    const AstNode *node = unwrap_parens(expr);
    if (node == NULL || state->ctx->failed) return ttac_operand_none();

    switch (node->kind) {
    case AST_INTEGER_EXPR: {
        const StaticNodeInfo *info = static_node_info(state->analysis, node);
        if (info == NULL || !info->constant_known) {
            state->ctx->failed = true;
            return ttac_operand_none();
        }
        return ttac_operand_const_bits(ttac_type_i32(), info->constant_bits);
    }

    case AST_NAME_EXPR:
    case AST_ARRAY_SUBSCRIPT_EXPR: {
        TtacOperand addr;
        TtacType elem_type;
        TtacOperand loaded;
        if (!lower_lvalue_addr(state, node, &addr, &elem_type))
            return ttac_operand_none();
        loaded = emit_load(state, elem_type, addr, node->span);
        if (state->ctx->failed || loaded.kind == TTAC_OPERAND_NONE)
            return ttac_operand_none();
        return promote_to_i32(state, loaded, node->span);
    }

    case AST_CALL_EXPR:
        return lower_call_expr(state, (const AstCallExpr *)node, true);

    case AST_MMIO_READ_EXPR: {
        const AstMmioReadExpr *mmio = (const AstMmioReadExpr *)node;
        TtacOperand addr = lower_mmio_address(state, mmio->address);
        TtacOperand dst;
        TtacInst inst;
        if (state->ctx->failed || addr.kind == TTAC_OPERAND_NONE)
            return ttac_operand_none();
        dst = ttac_function_new_temp(state->ctx, state->func, ttac_type_i32());
        if (state->ctx->failed) return ttac_operand_none();
        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_VOLATILE_LOAD16;
        inst.op_type = ttac_type_i32();
        inst.result = dst;
        inst.operands[0] = addr;
        inst.operand_count = 1;
        inst.span = node->span;
        if (!emit_inst(state, &inst)) return ttac_operand_none();
        return dst;
    }

    case AST_UNARY_EXPR: {
        const AstUnaryExpr *unary = (const AstUnaryExpr *)node;
        /* 直接带负号的整数字面量（含 -2147483648）直接生成规范负常量操作数。 */
        if (unary->operation == AST_UNARY_NEGATE &&
            unary->operand->kind == AST_INTEGER_EXPR) {
            const StaticNodeInfo *info = static_node_info(state->analysis, node);
            if (info != NULL && info->constant_known) {
                return ttac_operand_const_bits(ttac_type_i32(), info->constant_bits);
            }
        }
        if (unary->operation == AST_UNARY_PRE_INCREMENT ||
            unary->operation == AST_UNARY_PRE_DECREMENT) {
            TtacOperand addr;
            TtacType elem_type;
            TtacOperand old_val;
            TtacOperand old_i32;
            TtacOperand sum_i32;
            TtacOperand new_stored;
            TtacOpcode op = unary->operation == AST_UNARY_PRE_INCREMENT
                ? TTAC_OP_ADD : TTAC_OP_SUB;

            if (!lower_lvalue_addr(state, unary->operand, &addr, &elem_type))
                return ttac_operand_none();
            old_val = emit_load(state, elem_type, addr, node->span);
            if (state->ctx->failed || old_val.kind == TTAC_OPERAND_NONE)
                return ttac_operand_none();
            old_i32 = promote_to_i32(state, old_val, node->span);
            if (state->ctx->failed || old_i32.kind == TTAC_OPERAND_NONE)
                return ttac_operand_none();
            sum_i32 = emit_binary_op(state, op, ttac_type_i32(), ttac_type_i32(),
                                     old_i32, ttac_operand_const(ttac_type_i32(), 1),
                                     node->span);
            if (state->ctx->failed || sum_i32.kind == TTAC_OPERAND_NONE)
                return ttac_operand_none();
            new_stored = narrow_from_i32(state, sum_i32, elem_type, node->span);
            if (state->ctx->failed || new_stored.kind == TTAC_OPERAND_NONE)
                return ttac_operand_none();
            if (!emit_store(state, elem_type, new_stored, addr, node->span))
                return ttac_operand_none();
            return promote_to_i32(state, new_stored, node->span);
        }

        {
            TtacOperand val = lower_rvalue(state, unary->operand);
            if (state->ctx->failed || val.kind == TTAC_OPERAND_NONE)
                return ttac_operand_none();
            switch (unary->operation) {
            case AST_UNARY_PLUS:
                return val;
            case AST_UNARY_NEGATE:
                return emit_unary_op(state, TTAC_OP_NEG, ttac_type_i32(),
                                     ttac_type_i32(), val, node->span);
            case AST_UNARY_BITWISE_NOT:
                return emit_unary_op(state, TTAC_OP_NOT, ttac_type_i32(),
                                     ttac_type_i32(), val, node->span);
            case AST_UNARY_LOGICAL_NOT: {
                TtacOperand truth = emit_unary_op(state, TTAC_OP_TRUTH, ttac_type_i32(),
                                                  ttac_type_i1(), val, node->span);
                TtacOperand inv;
                if (state->ctx->failed || truth.kind == TTAC_OPERAND_NONE)
                    return ttac_operand_none();
                inv = emit_unary_op(state, TTAC_OP_LNOT, ttac_type_i1(),
                                    ttac_type_i1(), truth, node->span);
                if (state->ctx->failed || inv.kind == TTAC_OPERAND_NONE)
                    return ttac_operand_none();
                return promote_to_i32(state, inv, node->span);
            }
            default:
                break;
            }
        }
        break;
    }

    case AST_BINARY_EXPR: {
        const AstBinaryExpr *binary = (const AstBinaryExpr *)node;
        TtacCmpPred pred;
        TtacOpcode bop = TTAC_OP_ADD;
        TtacOperand lhs;
        TtacOperand rhs;

        if (binary->operation == AST_BINARY_LOGICAL_AND ||
            binary->operation == AST_BINARY_LOGICAL_OR) {
            return lower_short_circuit_value(state, node);
        }

        lhs = lower_rvalue(state, binary->left);
        if (state->ctx->failed || lhs.kind == TTAC_OPERAND_NONE)
            return ttac_operand_none();
        rhs = lower_rvalue(state, binary->right);
        if (state->ctx->failed || rhs.kind == TTAC_OPERAND_NONE)
            return ttac_operand_none();

        if (is_comparison_op(binary->operation, &pred)) {
            TtacOperand cmp = emit_icmp(state, pred, lhs, rhs, node->span);
            if (state->ctx->failed || cmp.kind == TTAC_OPERAND_NONE)
                return ttac_operand_none();
            return promote_to_i32(state, cmp, node->span);
        }

        switch (binary->operation) {
        case AST_BINARY_ADD: bop = TTAC_OP_ADD; break;
        case AST_BINARY_SUB: bop = TTAC_OP_SUB; break;
        case AST_BINARY_MUL: bop = TTAC_OP_MUL; break;
        case AST_BINARY_DIV: bop = TTAC_OP_SDIV; break;
        case AST_BINARY_REM: bop = TTAC_OP_SREM; break;
        case AST_BINARY_SHIFT_LEFT: bop = TTAC_OP_SHL; break;
        case AST_BINARY_SHIFT_RIGHT_ARITHMETIC: bop = TTAC_OP_ASHR; break;
        case AST_BINARY_SHIFT_RIGHT_LOGICAL: bop = TTAC_OP_LSHR; break;
        case AST_BINARY_BIT_AND: bop = TTAC_OP_AND; break;
        case AST_BINARY_BIT_XOR: bop = TTAC_OP_XOR; break;
        case AST_BINARY_BIT_OR: bop = TTAC_OP_OR; break;
        default:
            state->ctx->failed = true;
            return ttac_operand_none();
        }
        return emit_binary_op(state, bop, ttac_type_i32(), ttac_type_i32(),
                              lhs, rhs, node->span);
    }

    default:
        break;
    }

    state->ctx->failed = true;
    return ttac_operand_none();
}

/* ---------- 语句与控制流降低 ---------- */
static bool lower_stmt(LoweringState *state, const AstNode *stmt)
{
    if (stmt == NULL || state->ctx->failed) return false;
    if (state->block == NULL) return true;

    switch (stmt->kind) {
    case AST_EMPTY_STMT:
        return true;

    case AST_COMPOUND_STMT: {
        const AstCompoundStmt *compound = (const AstCompoundStmt *)stmt;
        const AstNodeListItem *item;
        for (item = compound->statements->head; item != NULL; item = item->next) {
            if (state->block == NULL) break;
            if (!lower_stmt(state, item->node)) return false;
        }
        return true;
    }

    case AST_EXPR_STMT: {
        const AstNode *expr = unwrap_parens(((const AstExprStmt *)stmt)->expression);
        if (expr->kind == AST_CALL_EXPR) {
            (void)lower_call_expr(state, (const AstCallExpr *)expr, false);
            return !state->ctx->failed;
        }
        (void)lower_rvalue(state, expr);
        return !state->ctx->failed;
    }

    case AST_ASSIGN_STMT: {
        const AstAssignStmt *assign = (const AstAssignStmt *)stmt;
        const AstNode *target = unwrap_parens(assign->target);

        if (target->kind == AST_MMIO_LOCATION) {
            const AstMmioLocation *loc = (const AstMmioLocation *)target;
            TtacOperand mmio_addr = lower_mmio_address(state, loc->address);
            TtacOperand rhs_val;
            TtacInst vstore;
            if (state->ctx->failed || mmio_addr.kind == TTAC_OPERAND_NONE) return false;
            rhs_val = lower_rvalue(state, assign->value);
            if (state->ctx->failed || rhs_val.kind == TTAC_OPERAND_NONE) return false;
            memset(&vstore, 0, sizeof(vstore));
            vstore.opcode = TTAC_OP_VOLATILE_STORE16;
            vstore.op_type = ttac_type_i32();
            vstore.result = ttac_operand_none();
            vstore.operands[0] = mmio_addr;
            vstore.operands[1] = rhs_val;
            vstore.operand_count = 2;
            vstore.span = stmt->span;
            return emit_inst(state, &vstore);
        }

        {
            TtacOperand lhs_addr;
            TtacType lhs_type;
            TtacOperand rhs_val;
            TtacOperand stored_val;
            if (!lower_lvalue_addr(state, target, &lhs_addr, &lhs_type))
                return false;
            rhs_val = lower_rvalue(state, assign->value);
            if (state->ctx->failed || rhs_val.kind == TTAC_OPERAND_NONE)
                return false;
            stored_val = narrow_from_i32(state, rhs_val, lhs_type, stmt->span);
            if (state->ctx->failed || stored_val.kind == TTAC_OPERAND_NONE)
                return false;
            return emit_store(state, lhs_type, stored_val, lhs_addr, stmt->span);
        }
    }

    case AST_IF_STMT: {
        const AstIfStmt *if_stmt = (const AstIfStmt *)stmt;
        uint32_t gid = state->func->next_label_id++;
        const char *then_label = ttac_function_new_label(state->ctx, state->func, "if.then", gid);
        const char *end_label = ttac_function_new_label(state->ctx, state->func, "if.end", gid);
        if (then_label == NULL || end_label == NULL) return false;

        if (if_stmt->else_branch == NULL) {
            if (!lower_branch(state, if_stmt->condition, then_label, end_label))
                return false;
            state->block = ttac_function_add_block(state->ctx, state->func, then_label);
            if (state->block == NULL) return false;
            if (!lower_stmt(state, if_stmt->then_branch)) return false;
            if (state->block != NULL && !emit_jmp(state, end_label, stmt->span))
                return false;
            state->block = ttac_function_add_block(state->ctx, state->func, end_label);
            return state->block != NULL;
        } else {
            const char *else_label = ttac_function_new_label(state->ctx, state->func, "if.else", gid);
            bool then_open;
            bool else_open;
            if (else_label == NULL) return false;
            if (!lower_branch(state, if_stmt->condition, then_label, else_label))
                return false;

            state->block = ttac_function_add_block(state->ctx, state->func, then_label);
            if (state->block == NULL) return false;
            if (!lower_stmt(state, if_stmt->then_branch)) return false;
            then_open = (state->block != NULL);
            if (then_open && !emit_jmp(state, end_label, stmt->span))
                return false;

            state->block = ttac_function_add_block(state->ctx, state->func, else_label);
            if (state->block == NULL) return false;
            if (!lower_stmt(state, if_stmt->else_branch)) return false;
            else_open = (state->block != NULL);
            if (else_open && !emit_jmp(state, end_label, stmt->span))
                return false;

            if (then_open || else_open) {
                state->block = ttac_function_add_block(state->ctx, state->func, end_label);
                return state->block != NULL;
            }
            state->block = NULL;
            return true;
        }
    }

    case AST_WHILE_STMT: {
        const AstWhileStmt *while_stmt = (const AstWhileStmt *)stmt;
        uint32_t gid = state->func->next_label_id++;
        const char *cond_label = ttac_function_new_label(state->ctx, state->func, "while.cond", gid);
        const char *body_label = ttac_function_new_label(state->ctx, state->func, "while.body", gid);
        const char *end_label = ttac_function_new_label(state->ctx, state->func, "while.end", gid);
        LoopTargets loop;

        if (cond_label == NULL || body_label == NULL || end_label == NULL)
            return false;
        if (!emit_jmp(state, cond_label, stmt->span))
            return false;

        state->block = ttac_function_add_block(state->ctx, state->func, cond_label);
        if (state->block == NULL) return false;
        if (!lower_branch(state, while_stmt->condition, body_label, end_label))
            return false;

        loop = (LoopTargets){cond_label, end_label, state->loop_stack};
        state->loop_stack = &loop;

        state->block = ttac_function_add_block(state->ctx, state->func, body_label);
        if (state->block == NULL) {
            state->loop_stack = loop.outer;
            return false;
        }
        if (!lower_stmt(state, while_stmt->body)) {
            state->loop_stack = loop.outer;
            return false;
        }
        state->loop_stack = loop.outer;

        if (state->block != NULL && !emit_jmp(state, cond_label, stmt->span))
            return false;

        state->block = ttac_function_add_block(state->ctx, state->func, end_label);
        return state->block != NULL;
    }

    case AST_BREAK_STMT:
        if (state->loop_stack == NULL) return false;
        return emit_jmp(state, state->loop_stack->end_label, stmt->span);

    case AST_CONTINUE_STMT:
        if (state->loop_stack == NULL) return false;
        return emit_jmp(state, state->loop_stack->cond_label, stmt->span);

    case AST_RETURN_STMT: {
        const AstReturnStmt *ret = (const AstReturnStmt *)stmt;
        if (ret->expression == NULL) {
            return emit_ret(state, ttac_type_void(), ttac_operand_none(), stmt->span);
        }
        {
            TtacOperand val32 = lower_rvalue(state, ret->expression);
            TtacOperand narrowed;
            if (state->ctx->failed || val32.kind == TTAC_OPERAND_NONE) return false;
            narrowed = narrow_from_i32(state, val32, state->func->return_type, stmt->span);
            if (state->ctx->failed || narrowed.kind == TTAC_OPERAND_NONE) return false;
            return emit_ret(state, state->func->return_type, narrowed, stmt->span);
        }
    }

    default:
        break;
    }
    return false;
}

/* ---------- 函数声明与定义降低 ---------- */
static bool add_function_signature_params(LoweringState *state, TtacFunction *fn,
                                          const AstNodeList *parameters,
                                          bool bind_symbols)
{
    const AstNodeListItem *item;
    for (item = parameters->head; item != NULL; item = item->next) {
        const AstParamDecl *pdecl = (const AstParamDecl *)item->node;
        TtacType elem_type = ttac_type_from_ast(pdecl->type);
        TtacType ptype = pdecl->parameter_kind == AST_PARAM_ARRAY
            ? ttac_type_addr(elem_type) : elem_type;
        const char *arg_name = lower_printf(state, "arg.%s", pdecl->name);
        TtacParam *tp;

        if (arg_name == NULL) return false;
        tp = ttac_function_add_param(state->ctx, fn, arg_name, pdecl->name,
                                     ptype, pdecl->base.span);
        if (tp == NULL) return false;
        if (bind_symbols) {
            const NameBinding *pbind = name_binding_find(state->names, item->node);
            if (pbind == NULL || pbind->symbol == NULL) return false;
            state->param_operands[pbind->symbol->id] =
                ttac_operand_param(tp->name, tp->value_id, tp->type);
        }
    }
    return true;
}

static bool lower_function_definition(LoweringState *state, const AstFunctionDef *def)
{
    const NameBinding *fn_bind = name_binding_find(state->names, (const AstNode *)def);
    const StaticNodeInfo *fn_info = static_node_info(state->analysis, (const AstNode *)def);
    const AstNodeListItem *item;
    TtacFunction *fn;

    if (fn_bind == NULL || fn_bind->symbol == NULL || fn_info == NULL) return false;
    if (def->return_type != AST_TYPE_VOID && fn_info->flow.can_fallthrough) return false;

    fn = ttac_module_add_function(state->ctx, state->module,
                                  state->symbol_names[fn_bind->symbol->id],
                                  ttac_type_from_ast(def->return_type),
                                  true, def->base.span);
    if (fn == NULL) return false;
    state->func = fn;
    state->loop_stack = NULL;

    if (!add_function_signature_params(state, fn, def->parameters, true))
        return false;

    /* 1. 为标量形参声明局部对象槽位（TV-NORM-02），数组形参不声明 local。 */
    for (item = def->parameters->head; item != NULL; item = item->next) {
        const AstParamDecl *pdecl = (const AstParamDecl *)item->node;
        if (pdecl->parameter_kind == AST_PARAM_SCALAR) {
            if (ttac_function_add_local(state->ctx, fn, pdecl->name,
                                        ttac_type_from_ast(pdecl->type),
                                        true, false, pdecl->base.span) == NULL)
                return false;
        }
    }

    /* 2. 声明函数体顶层用户局部对象。 */
    for (item = def->body->declarations->head; item != NULL; item = item->next) {
        const NameBinding *lbind = name_binding_find(state->names, item->node);
        if (lbind == NULL || lbind->symbol == NULL) return false;
        if (ttac_function_add_local(state->ctx, fn, lbind->symbol->name,
                                    symbol_object_type(state, lbind->symbol),
                                    false, false, item->node->span) == NULL)
            return false;
    }

    /* 3. 创建 entry 块，并把所有标量形参值写入对应的局部对象槽位。 */
    state->block = ttac_function_add_block(state->ctx, fn, "entry");
    if (state->block == NULL) return false;

    for (item = def->parameters->head; item != NULL; item = item->next) {
        const AstParamDecl *pdecl = (const AstParamDecl *)item->node;
        if (pdecl->parameter_kind == AST_PARAM_SCALAR) {
            const NameBinding *pbind = name_binding_find(state->names, item->node);
            TtacType elem = ttac_type_from_ast(pdecl->type);
            if (!emit_store(state, elem, state->param_operands[pbind->symbol->id],
                            ttac_operand_local_addr(pdecl->name, elem),
                            pdecl->base.span))
                return false;
        }
    }

    /* 4. 降低函数体语句列表。 */
    if (!lower_stmt(state, (const AstNode *)def->body))
        return false;

    /* 5. 处理函数体末尾尚未终结的基本块。 */
    if (state->block != NULL) {
        if (fn->return_type.kind == TTAC_TYPE_VOID) {
            if (!emit_ret(state, ttac_type_void(), ttac_operand_none(), def->base.span))
                return false;
        } else {
            /* 前端流检查已证明该块静态不可达（如 while(1){} 的语法退出块）；
             * 补入类型相容的不可达终结指令以满足 TV-CFG-02 与 TV-CFG-03。
             */
            if (!emit_ret(state, fn->return_type,
                          ttac_operand_const(fn->return_type, 0), def->base.span))
                return false;
        }
    }

    state->func = NULL;
    return !state->ctx->failed;
}

/* ---------- 翻译单元入口 ---------- */
static bool has_function_named(const NameResolutionContext *names, const char *name)
{
    const NameSymbol *sym;
    for (sym = names->symbols; sym != NULL; sym = sym->next) {
        if (sym->kind == NAME_FUNCTION && strcmp(sym->name, name) == 0) return true;
    }
    return false;
}

bool ttac_lower_translation_unit(TtacContext *context, const char *module_name)
{
    LoweringState state;
    const NameSymbol *sym;
    const AstTranslationUnit *unit;
    const AstNodeListItem *item;
    bool ok = false;

    if (context == NULL || context->failed ||
        context->ast == NULL || context->ast->failed || context->ast->root == NULL ||
        context->ast->root->kind != AST_TRANSLATION_UNIT ||
        context->names == NULL || !context->names->ran || context->names->failed ||
        name_diagnostic_count(context->names) != 0 ||
        context->analysis == NULL || context->analysis->failed ||
        static_diagnostic_count(context->analysis) != 0) {
        return false;
    }

    memset(&state, 0, sizeof(state));
    state.ctx = context;
    state.ast = context->ast;
    state.names = context->names;
    state.analysis = context->analysis;
    state.symbol_count = context->names->symbol_count;

    state.symbol_names = calloc(state.symbol_count + 1, sizeof(*state.symbol_names));
    state.param_operands = calloc(state.symbol_count + 1, sizeof(*state.param_operands));
    if (state.symbol_names == NULL || state.param_operands == NULL) {
        free(state.symbol_names);
        free(state.param_operands);
        context->failed = true;
        return false;
    }

    state.module = ttac_module_create(context, module_name != NULL ? module_name : "minic");
    if (state.module == NULL) goto cleanup;

    /* 1. 计算确定性的 TTAC 符号名：与函数同名的全局对象改编为 @global.<name>（TV-NAME-03）。 */
    for (sym = state.names->symbols; sym != NULL; sym = sym->next) {
        if (sym->kind == NAME_OBJECT && sym->storage == NAME_GLOBAL &&
            has_function_named(state.names, sym->name)) {
            state.symbol_names[sym->id] = lower_printf(&state, "global.%s", sym->name);
            if (state.symbol_names[sym->id] == NULL) goto cleanup;
        } else {
            state.symbol_names[sym->id] = sym->name;
        }
    }

    /* 2. 按声明顺序输出所有全局对象（统一使用 zero 初始化器，TV-INIT-02）。 */
    for (sym = state.names->symbols; sym != NULL; sym = sym->next) {
        if (sym->kind == NAME_OBJECT && sym->storage == NAME_GLOBAL) {
            if (ttac_module_add_global(context, state.module,
                                       state.symbol_names[sym->id], sym->name,
                                       symbol_object_type(&state, sym),
                                       TTAC_GLOBAL_INIT_ZERO,
                                       ttac_operand_none(),
                                       sym->declaration->span) == NULL)
                goto cleanup;
        }
    }

    /* 3. 为本模块仅有原型、无定义的函数输出 declare func。 */
    for (sym = state.names->symbols; sym != NULL; sym = sym->next) {
        if (sym->kind == NAME_FUNCTION && sym->definition == NULL) {
            TtacFunction *decl = ttac_module_add_function(
                context, state.module, state.symbol_names[sym->id],
                ttac_type_from_ast(sym->type), false, sym->declaration->span);
            if (decl == NULL ||
                !add_function_signature_params(&state, decl, sym->parameters, false))
                goto cleanup;
        }
    }

    /* 4. 按源码顺序降低每个函数定义。 */
    unit = (const AstTranslationUnit *)state.ast->root;
    for (item = unit->declarations->head; item != NULL; item = item->next) {
        if (item->node->kind == AST_FUNCTION_DEF) {
            if (!lower_function_definition(&state, (const AstFunctionDef *)item->node))
                goto cleanup;
        }
    }

    context->validation_mode = TTAC_VALIDATE_MINIC_CANONICAL;
    ok = !context->failed;

cleanup:
    free(state.symbol_names);
    free(state.param_operands);
    return ok;
}
