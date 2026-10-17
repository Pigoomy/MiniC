/**
 * MiniC 结构化控制流与程序级约束
 *
 * 流摘要只决定可达末尾和跳转效果；所有节点仍接受局部静态检查。
 * 内层 while 消费自身 break/continue，防止它们错误地使外层常量真循环可退出。
 */
#include "semantic_internal.h"
#include "flow_check.h"
#include <string.h>

static StaticFlowSummary fallthrough_flow(void)
{
    return (StaticFlowSummary){true, true, false, false, false};
}

static void merge_exits(StaticFlowSummary *destination, StaticFlowSummary source)
{
    destination->can_break |= source.can_break;
    destination->can_continue |= source.can_continue;
    destination->can_return |= source.can_return;
}

static void compound_flow(StaticAnalysisContext *context, StaticNodeInfo *info)
{
    const AstCompoundStmt *compound = (const AstCompoundStmt *)info->node;
    const AstNodeListItem *item;
    StaticFlowSummary summary = fallthrough_flow();
    for (item = compound->statements->head; item != NULL; item = item->next) {
        const StaticFlowSummary child = semantic_info(context, item->node)->flow;
        if (summary.can_fallthrough) {
            merge_exits(&summary, child);
            summary.can_fallthrough = child.can_fallthrough;
        }
    }
    info->flow = summary;
}

static void selection_flow(StaticAnalysisContext *context, StaticNodeInfo *info)
{
    const AstIfStmt *selection = (const AstIfStmt *)info->node;
    const StaticNodeInfo *condition = semantic_info(context, selection->condition);
    StaticFlowSummary then_flow = semantic_info(context, selection->then_branch)->flow;
    StaticFlowSummary else_flow = selection->else_branch == NULL ? fallthrough_flow() :
        semantic_info(context, selection->else_branch)->flow;
    if (condition->valid && condition->constant_known)
        info->flow = condition->constant_bits == 0 ? else_flow : then_flow;
    else {
        info->flow = then_flow;
        info->flow.can_fallthrough |= else_flow.can_fallthrough;
        merge_exits(&info->flow, else_flow);
    }
}

static void iteration_flow(StaticAnalysisContext *context, StaticNodeInfo *info)
{
    const AstWhileStmt *iteration = (const AstWhileStmt *)info->node;
    const StaticNodeInfo *condition = semantic_info(context, iteration->condition);
    StaticFlowSummary body = semantic_info(context, iteration->body)->flow;
    info->flow = fallthrough_flow();
    if (condition->valid && condition->constant_known && condition->constant_bits == 0) return;
    info->flow.can_return = body.can_return;
    if (condition->valid && condition->constant_known) info->flow.can_fallthrough = body.can_break;
}

static void check_function_signature(StaticAnalysisContext *context, const AstNode *node)
{
    if (semantic_is_interrupt(semantic_function_name(node)) &&
        (semantic_function_type(node) != AST_TYPE_VOID || semantic_parameters(node)->count != 0))
        static_report(context, node, "SS-FUNC-03", "interrupt entry must have signature void(void)");
}

static void check_call_policy(StaticAnalysisContext *context, size_t index)
{
    const SemanticRecord *record = &context->names->index->records[index];
    const NameSymbol *callee = record->binding.symbol;
    if (callee == NULL) return;
    if (semantic_is_interrupt(callee->name))
        static_report(context, record->binding.node, "SS-FUNC-03", "MiniC code must not call interrupt entry '%s'", callee->name);
    else if (record->function != SIZE_MAX &&
             semantic_is_interrupt(semantic_function_name(context->nodes[record->function].node)))
        static_report(context, record->binding.node, "SS-FUNC-04", "interrupt entry must not call ordinary function '%s'", callee->name);
    /* 基础规则禁止中断调用普通函数，也禁止任意 MiniC 调用中断入口；
     * 两者已排除中断的直接/间接递归，普通函数递归不受限制。
     */
}

bool static_check_pass_c(StaticAnalysisContext *context)
{
    size_t position;
    const NameSymbol *symbol;
    const NameSymbol *main_symbol = NULL;
    if (context == NULL || context->failed || !(context->completed_passes & STATIC_PASS_B)) return false;
    if (context->completed_passes & STATIC_PASS_C) return context->diagnostics.count == 0;
    position = context->node_count;
    while (position != 0 && !context->failed) {
        size_t index = --position;
        StaticNodeInfo *info = &context->nodes[index];
        const AstNode *node = info->node;
        if (semantic_is_statement(node->kind)) info->flow = fallthrough_flow();
        switch (node->kind) {
        case AST_COMPOUND_STMT: compound_flow(context, info); break;
        case AST_IF_STMT: selection_flow(context, info); break;
        case AST_WHILE_STMT: iteration_flow(context, info); break;
        case AST_RETURN_STMT:
            info->flow.can_fallthrough = false;
            info->flow.can_return = true;
            break;
        case AST_BREAK_STMT: case AST_CONTINUE_STMT:
            if (context->names->index->records[index].loop == SIZE_MAX) {
                static_report(context, node, "SS-STMT-03", "%s must be inside a while loop",
                              node->kind == AST_BREAK_STMT ? "break" : "continue");
                info->valid = false;
            }
            info->flow.can_fallthrough = false;
            info->flow.can_break = node->kind == AST_BREAK_STMT;
            info->flow.can_continue = node->kind == AST_CONTINUE_STMT;
            break;
        case AST_CALL_EXPR: check_call_policy(context, index); break;
        case AST_FUNCTION_DECL: check_function_signature(context, node); break;
        case AST_FUNCTION_DEF: {
            const AstFunctionDef *function = (const AstFunctionDef *)node;
            check_function_signature(context, node);
            info->flow = semantic_info(context, (const AstNode *)function->body)->flow;
            if (function->return_type == AST_TYPE_VOID) info->implicit_retvoid = info->flow.can_fallthrough;
            else if (info->flow.can_fallthrough)
                static_report(context, node, "SS-FLOW-05", "non-void function '%s' may reach its end without returning", function->name);
            break;
        }
        default: break;
        }
    }
    for (symbol = context->names->symbols; symbol != NULL; symbol = symbol->next)
        if (symbol->kind == NAME_FUNCTION && strcmp(symbol->name, "main") == 0) main_symbol = symbol;
    if (!context->failed && (main_symbol == NULL || main_symbol->definition_count != 1 ||
        main_symbol->definition->return_type != AST_TYPE_VOID || main_symbol->definition->parameters->count != 0))
        static_report(context, main_symbol == NULL ? context->ast->root : main_symbol->declaration,
                      "SS-FUNC-02", "program must define exactly one void main(void)");
    context->completed_passes |= STATIC_PASS_C;
    return !context->failed && context->diagnostics.count == 0;
}
