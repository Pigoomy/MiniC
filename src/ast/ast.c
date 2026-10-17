/**
 * MiniC AST 节点、列表与构造函数
 *
 * 所有对象由同一 AstContext 的 arena 拥有。构造函数不分配物理地址，
 * 不折叠表达式，也不诊断未声明名称、非法数组长度或 break 的循环上下文。
 */
#include "ast.h"

#include <assert.h>
#include <string.h>

/* ============================================================================
 * 第一部分：通用构造辅助与源位置
 * ============================================================================ */
static bool require_fields(AstContext *context, bool valid)
{
    if (context == NULL || context->failed) return false;
    if (!valid) context->failed = true;
    return valid;
}

static void *new_node(AstContext *context, size_t size, AstNodeKind kind,
                       SourceSpan span)
{
    AstNode *node = ast_context_alloc(context, size);
    if (node != NULL) {
        memset(node, 0, size);
        node->kind = kind;
        node->span = span;
    }
    return node;
}

SourceSpan source_span_join(SourceSpan first, SourceSpan last)
{
    assert(first.file == last.file);
    return (SourceSpan){first.file, first.begin, last.end};
}

AstNodeList *ast_node_list_new(AstContext *context)
{
    AstNodeList *list = ast_context_alloc(context, sizeof(*list));
    if (list != NULL) *list = (AstNodeList){0};
    return list;
}

bool ast_node_list_append(AstContext *context, AstNodeList *list, AstNode *node)
{
    AstNodeListItem *item;
    if (!require_fields(context, list != NULL && node != NULL)) return false;
    if (!require_fields(context, list->count != SIZE_MAX)) return false;
    item = ast_context_alloc(context, sizeof(*item));
    if (item == NULL) return false;
    *item = (AstNodeListItem){node, NULL};
    if (list->tail == NULL) list->head = item;
    else list->tail->next = item;
    list->tail = item;
    list->count++;
    return true;
}

/* ============================================================================
 * 第二部分：程序、声明和函数
 * ============================================================================ */
AstTranslationUnit *ast_make_translation_unit(AstContext *context, AstNodeList *declarations, SourceSpan span)
{
    AstTranslationUnit *node;
    if (!require_fields(context, declarations != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_TRANSLATION_UNIT, span);
    if (node != NULL) node->declarations = declarations;
    return node;
}

AstVarDecl *ast_make_var_decl(AstContext *context, AstTypeSpec type, const char *name, SourceSpan span)
{
    AstVarDecl *node;
    if (!require_fields(context, name != NULL && ast_type_spec_name(type) != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_VAR_DECL, span);
    if (node != NULL) { node->type = type; node->name = name; }
    return node;
}

AstArrayDecl *ast_make_array_decl(AstContext *context, AstTypeSpec type, const char *name,
                                  AstIntegerExpr *length, SourceSpan span)
{
    AstArrayDecl *node;
    if (!require_fields(context, name != NULL && ast_type_spec_name(type) != NULL &&
                        length != NULL && length->base.kind == AST_INTEGER_EXPR)) return NULL;
    node = new_node(context, sizeof(*node), AST_ARRAY_DECL, span);
    if (node != NULL) { node->type = type; node->name = name; node->length = length; }
    return node;
}

AstParamDecl *ast_make_param_decl(AstContext *context, AstTypeSpec type, const char *name,
                                  AstParamKind kind, AstIntegerExpr *length, SourceSpan span)
{
    AstParamDecl *node;
    if (!require_fields(context, name != NULL && ast_type_spec_name(type) != NULL &&
        ((kind == AST_PARAM_SCALAR && length == NULL) ||
         (kind == AST_PARAM_ARRAY && length != NULL && length->base.kind == AST_INTEGER_EXPR)))) return NULL;
    node = new_node(context, sizeof(*node), AST_PARAM_DECL, span);
    if (node != NULL) { node->type = type; node->name = name; node->parameter_kind = kind; node->length = length; }
    return node;
}

AstFunctionDecl *ast_make_function_decl(AstContext *context, AstTypeSpec type, const char *name,
                                        AstNodeList *parameters, SourceSpan span)
{
    AstFunctionDecl *node;
    if (!require_fields(context, name != NULL && parameters != NULL && ast_type_spec_name(type) != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_FUNCTION_DECL, span);
    if (node != NULL) { node->return_type = type; node->name = name; node->parameters = parameters; }
    return node;
}

AstFunctionDef *ast_make_function_def(AstContext *context, AstTypeSpec type, const char *name,
                                      AstNodeList *parameters, AstCompoundStmt *body, SourceSpan span)
{
    AstFunctionDef *node;
    if (!require_fields(context, name != NULL && parameters != NULL && ast_type_spec_name(type) != NULL &&
                        body != NULL && body->base.kind == AST_COMPOUND_STMT)) return NULL;
    node = new_node(context, sizeof(*node), AST_FUNCTION_DEF, span);
    if (node != NULL) { node->return_type = type; node->name = name; node->parameters = parameters; node->body = body; }
    return node;
}

/* ============================================================================
 * 第三部分：语句；else 分支和 return 表达式允许为空
 * ============================================================================ */
AstCompoundStmt *ast_make_compound_stmt(AstContext *context, AstNodeList *declarations, AstNodeList *statements, SourceSpan span)
{
    AstCompoundStmt *node;
    if (!require_fields(context, declarations != NULL && statements != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_COMPOUND_STMT, span);
    if (node != NULL) { node->declarations = declarations; node->statements = statements; }
    return node;
}

AstNode *ast_make_empty_stmt(AstContext *context, SourceSpan span) { return new_node(context, sizeof(AstNode), AST_EMPTY_STMT, span); }
AstNode *ast_make_break_stmt(AstContext *context, SourceSpan span) { return new_node(context, sizeof(AstNode), AST_BREAK_STMT, span); }
AstNode *ast_make_continue_stmt(AstContext *context, SourceSpan span) { return new_node(context, sizeof(AstNode), AST_CONTINUE_STMT, span); }

AstExprStmt *ast_make_expr_stmt(AstContext *context, AstNode *expression, SourceSpan span)
{
    AstExprStmt *node;
    if (!require_fields(context, expression != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_EXPR_STMT, span);
    if (node != NULL) node->expression = expression;
    return node;
}

AstAssignStmt *ast_make_assign_stmt(AstContext *context, AstNode *target, AstNode *value, SourceSpan span)
{
    AstAssignStmt *node;
    if (!require_fields(context, target != NULL && value != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_ASSIGN_STMT, span);
    if (node != NULL) { node->target = target; node->value = value; }
    return node;
}

AstIfStmt *ast_make_if_stmt(AstContext *context, AstNode *condition, AstNode *yes, AstNode *no, SourceSpan span)
{
    AstIfStmt *node;
    if (!require_fields(context, condition != NULL && yes != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_IF_STMT, span);
    if (node != NULL) { node->condition = condition; node->then_branch = yes; node->else_branch = no; }
    return node;
}

AstWhileStmt *ast_make_while_stmt(AstContext *context, AstNode *condition, AstNode *body, SourceSpan span)
{
    AstWhileStmt *node;
    if (!require_fields(context, condition != NULL && body != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_WHILE_STMT, span);
    if (node != NULL) { node->condition = condition; node->body = body; }
    return node;
}

AstReturnStmt *ast_make_return_stmt(AstContext *context, AstNode *expression, SourceSpan span)
{
    AstReturnStmt *node = new_node(context, sizeof(*node), AST_RETURN_STMT, span);
    if (node != NULL) node->expression = expression;
    return node;
}

/* ============================================================================
 * 第四部分：表达式；只保存结构，不进行折叠或范围检查
 * ============================================================================ */
AstIntegerExpr *ast_make_integer_expr(AstContext *context, const char *text, AstIntegerBase base,
                                      uint64_t magnitude, bool overflow, SourceSpan span)
{
    AstIntegerExpr *node;
    if (!require_fields(context, text != NULL && (base == AST_INTEGER_DECIMAL || base == AST_INTEGER_HEXADECIMAL))) return NULL;
    node = new_node(context, sizeof(*node), AST_INTEGER_EXPR, span);
    if (node != NULL) node->lexeme = (AstIntegerLexeme){text, base, magnitude, overflow};
    return node;
}

AstNameExpr *ast_make_name_expr(AstContext *context, const char *name, SourceSpan span)
{
    AstNameExpr *node;
    if (!require_fields(context, name != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_NAME_EXPR, span);
    if (node != NULL) node->name = name;
    return node;
}

AstParenExpr *ast_make_paren_expr(AstContext *context, AstNode *expression, SourceSpan span)
{
    AstParenExpr *node;
    if (!require_fields(context, expression != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_PAREN_EXPR, span);
    if (node != NULL) node->expression = expression;
    return node;
}

AstUnaryExpr *ast_make_unary_expr(AstContext *context, AstUnaryOp op, AstNode *operand, SourceSpan span)
{
    AstUnaryExpr *node;
    if (!require_fields(context, operand != NULL && ast_unary_op_name(op) != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_UNARY_EXPR, span);
    if (node != NULL) { node->operation = op; node->operand = operand; }
    return node;
}

AstBinaryExpr *ast_make_binary_expr(AstContext *context, AstBinaryOp op, AstNode *left, AstNode *right, SourceSpan span)
{
    AstBinaryExpr *node;
    if (!require_fields(context, left != NULL && right != NULL && ast_binary_op_name(op) != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_BINARY_EXPR, span);
    if (node != NULL) { node->operation = op; node->left = left; node->right = right; }
    return node;
}

AstArraySubscriptExpr *ast_make_array_subscript_expr(AstContext *context, const char *name, AstNode *index, SourceSpan span)
{
    AstArraySubscriptExpr *node;
    if (!require_fields(context, name != NULL && index != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_ARRAY_SUBSCRIPT_EXPR, span);
    if (node != NULL) { node->name = name; node->index = index; }
    return node;
}

AstCallExpr *ast_make_call_expr(AstContext *context, const char *name, AstNodeList *arguments, SourceSpan span)
{
    AstCallExpr *node;
    if (!require_fields(context, name != NULL && arguments != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_CALL_EXPR, span);
    if (node != NULL) { node->name = name; node->arguments = arguments; }
    return node;
}

/* ============================================================================
 * 第五部分：$ 地址、读取和写入位置
 * ============================================================================ */
AstMmioAddress *ast_make_mmio_integer_address(AstContext *context, AstIntegerExpr *integer, SourceSpan span)
{
    AstMmioAddress *node;
    if (!require_fields(context, integer != NULL && integer->base.kind == AST_INTEGER_EXPR)) return NULL;
    node = new_node(context, sizeof(*node), AST_MMIO_ADDRESS, span);
    if (node != NULL) { node->address_kind = AST_MMIO_INTEGER_ADDRESS; node->value.integer = integer; }
    return node;
}

AstMmioAddress *ast_make_mmio_name_address(AstContext *context, const char *name, SourceSpan span)
{
    AstMmioAddress *node;
    if (!require_fields(context, name != NULL)) return NULL;
    node = new_node(context, sizeof(*node), AST_MMIO_ADDRESS, span);
    if (node != NULL) { node->address_kind = AST_MMIO_NAME_ADDRESS; node->value.name = name; }
    return node;
}

AstMmioReadExpr *ast_make_mmio_read_expr(AstContext *context, AstMmioAddress *address, SourceSpan span)
{
    AstMmioReadExpr *node;
    if (!require_fields(context, address != NULL && address->base.kind == AST_MMIO_ADDRESS)) return NULL;
    node = new_node(context, sizeof(*node), AST_MMIO_READ_EXPR, span);
    if (node != NULL) node->address = address;
    return node;
}

AstMmioLocation *ast_make_mmio_location(AstContext *context, AstMmioAddress *address, SourceSpan span)
{
    AstMmioLocation *node;
    if (!require_fields(context, address != NULL && address->base.kind == AST_MMIO_ADDRESS)) return NULL;
    node = new_node(context, sizeof(*node), AST_MMIO_LOCATION, span);
    if (node != NULL) node->address = address;
    return node;
}

void ast_discard_node(AstContext *context, AstNode *node) { (void)context; (void)node; }
void ast_discard_list(AstContext *context, AstNodeList *list) { (void)context; (void)list; }

/* 名称表与枚举顺序一致；转换为 unsigned 后统一拦截负数和越界枚举。 */
const char *ast_node_kind_name(AstNodeKind kind)
{
    static const char *const names[] = {
        "TranslationUnit", "VarDecl", "ArrayDecl", "ParamDecl", "FunctionDecl", "FunctionDef",
        "EmptyStmt", "ExprStmt", "AssignStmt", "CompoundStmt", "IfStmt", "WhileStmt",
        "BreakStmt", "ContinueStmt", "ReturnStmt", "IntegerExpr", "NameExpr", "ParenExpr",
        "UnaryExpr", "BinaryExpr", "ArraySubscriptExpr", "CallExpr", "MmioAddress", "MmioReadExpr", "MmioLocation"
    };
    return (unsigned)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : NULL;
}
const char *ast_type_spec_name(AstTypeSpec type)
{
    static const char *const names[] = {"void", "int", "short", "char"};
    return (unsigned)type < sizeof(names) / sizeof(names[0]) ? names[type] : NULL;
}
const char *ast_unary_op_name(AstUnaryOp operation)
{
    static const char *const names[] = {"+", "-", "!", "~", "++", "--"};
    return (unsigned)operation < sizeof(names) / sizeof(names[0]) ? names[operation] : NULL;
}
const char *ast_binary_op_name(AstBinaryOp operation)
{
    static const char *const names[] = {"+", "-", "*", "/", "%", "<<", ">>", ">>>", "<", ">", "<=", ">=", "==", "!=", "&", "^", "|", "&&", "||"};
    return (unsigned)operation < sizeof(names) / sizeof(names[0]) ? names[operation] : NULL;
}
