/**
 * AST 共享先序遍历
 *
 * 子节点按源码顺序入栈后局部反转，保证弹出次序稳定。列表只顺序扫描一次，
 * 避免按下标反复访问链表造成平方复杂度；深表达式不使用递归遍历。
 */
#include "ast_internal.h"
#include <stdlib.h>

typedef struct WalkStack {
    AstWalkEntry *entries;
    size_t count;
    size_t capacity;
} WalkStack;

static bool push(WalkStack *stack, const AstNode *node, const char *role,
                   size_t index, size_t parent, size_t depth)
{
    if (node == NULL) return false;
    if (stack->count == stack->capacity) {
        size_t capacity;
        AstWalkEntry *entries;
        if (stack->capacity > SIZE_MAX / 2) return false;
        capacity = stack->capacity == 0 ? 32 : stack->capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*entries)) return false;
        entries = realloc(stack->entries, capacity * sizeof(*entries));
        if (entries == NULL) return false;
        stack->entries = entries;
        stack->capacity = capacity;
    }
    stack->entries[stack->count++] = (AstWalkEntry){node, parent, role, index, depth};
    return true;
}

static bool push_list(WalkStack *stack, const AstNodeList *list, const char *role,
                        size_t parent, size_t depth)
{
    const AstNodeListItem *item;
    size_t index = 0;
    if (list == NULL) return false;
    for (item = list->head; item != NULL; item = item->next) {
        if (!push(stack, item->node, role, index++, parent, depth)) return false;
    }
    return index == list->count;
}

/* 只枚举直接子节点，表达式类型推导和名字解析不在输出遍历中进行。 */
static bool push_children(WalkStack *stack, const AstNode *node, size_t parent, size_t depth)
{
#define CHILD(child, role) push(stack, (const AstNode *)(child), role, SIZE_MAX, parent, depth)
#define LIST(list, role) push_list(stack, list, role, parent, depth)
    switch (node->kind) {
    case AST_TRANSLATION_UNIT: return LIST(((const AstTranslationUnit *)node)->declarations, "declaration");
    case AST_ARRAY_DECL: return CHILD(((const AstArrayDecl *)node)->length, "length");
    case AST_PARAM_DECL: {
        const AstParamDecl *n = (const AstParamDecl *)node;
        return n->parameter_kind == AST_PARAM_SCALAR || CHILD(n->length, "length");
    }
    case AST_FUNCTION_DECL: return LIST(((const AstFunctionDecl *)node)->parameters, "parameter");
    case AST_FUNCTION_DEF: {
        const AstFunctionDef *n = (const AstFunctionDef *)node;
        return LIST(n->parameters, "parameter") && CHILD(n->body, "body");
    }
    case AST_COMPOUND_STMT: {
        const AstCompoundStmt *n = (const AstCompoundStmt *)node;
        return LIST(n->declarations, "declaration") && LIST(n->statements, "statement");
    }
    case AST_EXPR_STMT: return CHILD(((const AstExprStmt *)node)->expression, "expression");
    case AST_ASSIGN_STMT: {
        const AstAssignStmt *n = (const AstAssignStmt *)node;
        return CHILD(n->target, "target") && CHILD(n->value, "value");
    }
    case AST_IF_STMT: {
        const AstIfStmt *n = (const AstIfStmt *)node;
        return CHILD(n->condition, "condition") && CHILD(n->then_branch, "then") &&
            (n->else_branch == NULL || CHILD(n->else_branch, "else"));
    }
    case AST_WHILE_STMT: {
        const AstWhileStmt *n = (const AstWhileStmt *)node;
        return CHILD(n->condition, "condition") && CHILD(n->body, "body");
    }
    case AST_RETURN_STMT: {
        const AstReturnStmt *n = (const AstReturnStmt *)node;
        return n->expression == NULL || CHILD(n->expression, "expression");
    }
    case AST_PAREN_EXPR: return CHILD(((const AstParenExpr *)node)->expression, "expression");
    case AST_UNARY_EXPR: return CHILD(((const AstUnaryExpr *)node)->operand, "operand");
    case AST_BINARY_EXPR: {
        const AstBinaryExpr *n = (const AstBinaryExpr *)node;
        return CHILD(n->left, "left") && CHILD(n->right, "right");
    }
    case AST_ARRAY_SUBSCRIPT_EXPR: return CHILD(((const AstArraySubscriptExpr *)node)->index, "index");
    case AST_CALL_EXPR: return LIST(((const AstCallExpr *)node)->arguments, "argument");
    case AST_MMIO_ADDRESS: {
        const AstMmioAddress *n = (const AstMmioAddress *)node;
        return n->address_kind == AST_MMIO_NAME_ADDRESS || CHILD(n->value.integer, "integer");
    }
    case AST_MMIO_READ_EXPR: return CHILD(((const AstMmioReadExpr *)node)->address, "address");
    case AST_MMIO_LOCATION: return CHILD(((const AstMmioLocation *)node)->address, "address");
    case AST_VAR_DECL: case AST_EMPTY_STMT: case AST_BREAK_STMT: case AST_CONTINUE_STMT:
    case AST_INTEGER_EXPR: case AST_NAME_EXPR: return true;
    }
    return false;
#undef CHILD
#undef LIST
}

bool ast_walk(const AstNode *root, AstWalkCallback callback, void *user)
{
    WalkStack stack = {0};
    size_t next_id = 0;
    bool success = false;
    if (callback == NULL || !push(&stack, root, "root", SIZE_MAX, SIZE_MAX, 0)) goto cleanup;
    while (stack.count != 0) {
        const AstWalkEntry entry = stack.entries[--stack.count];
        const size_t first = stack.count;
        size_t left;
        size_t right;
        if (next_id == SIZE_MAX || entry.depth == SIZE_MAX ||
            !callback(&entry, next_id, user) ||
            !push_children(&stack, entry.node, next_id++, entry.depth + 1)) goto cleanup;
        left = first;
        right = stack.count;
        while (left < right && left < --right) {
            const AstWalkEntry saved = stack.entries[left];
            stack.entries[left++] = stack.entries[right];
            stack.entries[right] = saved;
        }
    }
    success = true;
cleanup:
    free(stack.entries);
    return success;
}
