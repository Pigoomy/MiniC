/**
 * MiniC 声明、表达式类型与静态常量
 *
 * Pass A 检查声明和字面量，Pass B 逆先序计算表达式事实并记录转换。
 * 所有 32 位运算使用 uint32_t 位模式或 int64_t 中间结果，避免宿主 C 的
 * 有符号溢出、负数移位或 INT_MIN / -1 产生未定义行为。
 */
#include "semantic_internal.h"
#include "flow_check.h"
#include <string.h>

/* ---------- 上下文与只读旁表 ---------- */
bool static_analysis_context_init(StaticAnalysisContext *context, const AstContext *ast,
                                  const NameResolutionContext *names, const PortCatalog *ports,
                                  LanguageProfile profile, size_t block_size)
{
    size_t index;
    if (context == NULL) return false;
    memset(context, 0, sizeof(*context));
    ast_context_init(&context->storage, block_size);
    if (ast == NULL || names == NULL || names->ast != ast || names->ports != ports ||
        !names->ran || names->failed || names->index == NULL || ast->root == NULL ||
        (profile != PROFILE_BASIC && profile != PROFILE_STANDARD && profile != PROFILE_ADVANCED)) return false;
    context->ast = ast;
    context->names = names;
    context->ports = ports;
    context->profile = profile;
    context->node_count = names->index->count;
    if (context->node_count > SIZE_MAX / sizeof(*context->nodes)) { context->failed = true; return false; }
    context->nodes = ast_context_alloc(&context->storage, context->node_count * sizeof(*context->nodes));
    if (context->nodes == NULL) { context->failed = true; return false; }
    memset(context->nodes, 0, context->node_count * sizeof(*context->nodes));
    for (index = 0; index < context->node_count; index++) context->nodes[index].node = names->index->records[index].binding.node;
    return true;
}

void static_analysis_context_destroy(StaticAnalysisContext *context)
{
    if (context == NULL) return;
    ast_context_destroy(&context->storage);
    memset(context, 0, sizeof(*context));
}

const StaticNodeInfo *static_node_info(const StaticAnalysisContext *context, const AstNode *node)
{
    size_t id;
    if (context == NULL || context->names == NULL || context->nodes == NULL) return NULL;
    id = semantic_index_find(context->names->index, node);
    return id == SIZE_MAX ? NULL : &context->nodes[id];
}

size_t static_diagnostic_count(const StaticAnalysisContext *context)
{
    return context == NULL ? 0 : context->diagnostics.count;
}

bool static_diagnostics_print(FILE *stream, const AstContext *ast, const StaticAnalysisContext *context)
{
    return context != NULL && semantic_diagnostics_print(stream, ast, &context->diagnostics);
}

const char *static_value_category_name(StaticValueCategory category)
{
    switch (category) {
    case STATIC_VALUE_INVALID: return "invalid";
    case STATIC_VALUE_NONE: return "no-value";
    case STATIC_VALUE_RVALUE: return "rvalue";
    case STATIC_VALUE_LVALUE: return "modifiable-lvalue";
    case STATIC_VALUE_ARRAY: return "array-designator";
    case STATIC_VALUE_MMIO_LOCATION: return "mmio-write-location";
    case STATIC_VALUE_ADDRESS: return "address";
    }
    return NULL;
}

const char *static_conversion_name(StaticConversionKind kind)
{
    switch (kind) {
    case STATIC_READ_I32: return "read.i32";
    case STATIC_SEXT_I8_I32: return "sext.i8.i32";
    case STATIC_SEXT_I16_I32: return "sext.i16.i32";
    case STATIC_TRUNC_I32_I8: return "trunc.i32.i8";
    case STATIC_TRUNC_I32_I16: return "trunc.i32.i16";
    case STATIC_ARRAY_ADDRESS: return "array-to-address";
    case STATIC_ARRAY_FORWARD: return "forward-array-address";
    case STATIC_VOLATILE_LOW16: return "volatile-low16";
    }
    return NULL;
}

/* ---------- Pass A：声明与字面量 ---------- */
static void check_literal(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const AstIntegerExpr *integer = (const AstIntegerExpr *)info->node;
    const AstIntegerLexeme *lexeme = &integer->lexeme;
    const SemanticRecord *record = &context->names->index->records[index];
    uint64_t maximum = lexeme->base == AST_INTEGER_HEXADECIMAL ? UINT32_MAX : INT32_MAX;
    bool direct_negative = false;
    if (record->parent != SIZE_MAX) {
        const AstNode *parent = context->nodes[record->parent].node;
        direct_negative = parent->kind == AST_UNARY_EXPR &&
            ((const AstUnaryExpr *)parent)->operation == AST_UNARY_NEGATE &&
            ((const AstUnaryExpr *)parent)->operand == info->node;
    }
    if (lexeme->base == AST_INTEGER_DECIMAL && direct_negative) maximum = UINT64_C(2147483648);
    if (lexeme->magnitude_overflow || lexeme->magnitude > maximum ||
        (lexeme->base != AST_INTEGER_DECIMAL && lexeme->base != AST_INTEGER_HEXADECIMAL)) {
        static_report(context, info->node, "SS-DECL-03", "integer literal '%s' is outside the permitted range", lexeme->text);
        return;
    }
    info->type = AST_TYPE_INT;
    info->category = STATIC_VALUE_RVALUE;
    info->valid = true;
    info->constant_known = true;
    info->constant_bits = (uint32_t)lexeme->magnitude;
}

static void check_declaration(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const AstNode *node = info->node;
    const AstIntegerExpr *length = NULL;
    bool parameter = node->kind == AST_PARAM_DECL;
    unsigned width;
    info->valid = true;
    info->category = STATIC_VALUE_NONE;
    if (node->kind == AST_VAR_DECL) info->type = ((const AstVarDecl *)node)->type;
    else if (node->kind == AST_ARRAY_DECL) {
        info->type = ((const AstArrayDecl *)node)->type;
        length = ((const AstArrayDecl *)node)->length;
    } else {
        const AstParamDecl *declaration = (const AstParamDecl *)node;
        info->type = declaration->type;
        if (declaration->parameter_kind == AST_PARAM_ARRAY) length = declaration->length;
    }
    width = semantic_type_width(info->type);
    if (width == 0) {
        static_report(context, node, "SS-DECL-01", "objects and parameters require char, short or int type");
        info->valid = false;
    }
    if (length != NULL) {
        const AstIntegerLexeme *lexeme = &length->lexeme;
        if (lexeme->magnitude_overflow || lexeme->magnitude == 0 || lexeme->magnitude > INT32_MAX) {
            static_report(context, (const AstNode *)length, "SS-DECL-02", "array length must be in 1..2147483647");
            info->valid = false;
        } else {
            info->array_length = (uint32_t)lexeme->magnitude;
            if (width != 0 && lexeme->magnitude > UINT64_MAX / width) context->failed = true;
            else info->object_bytes = lexeme->magnitude * width;
        }
    } else info->object_bytes = width;
    /* 数组形参的逻辑数组长度是说明性事实，不在这里预分配整块目标存储。 */
    info->zero_initialized = !parameter && context->names->index->records[index].function == SIZE_MAX;
}

bool static_check_pass_a(StaticAnalysisContext *context)
{
    size_t index;
    if (context == NULL || context->failed || context->nodes == NULL) return false;
    if (context->completed_passes & STATIC_PASS_A) return context->diagnostics.count == 0;
    for (index = 0; index < context->node_count && !context->failed; index++) {
        const AstNode *node = context->nodes[index].node;
        if (node->kind == AST_INTEGER_EXPR) check_literal(context, index);
        else if (node->kind == AST_VAR_DECL || node->kind == AST_ARRAY_DECL || node->kind == AST_PARAM_DECL)
            check_declaration(context, index);
        else if (node->kind == AST_FUNCTION_DECL || node->kind == AST_FUNCTION_DEF) {
            AstTypeSpec type = semantic_function_type(node);
            context->nodes[index].type = type;
            context->nodes[index].category = STATIC_VALUE_NONE;
            context->nodes[index].valid = type == AST_TYPE_VOID || semantic_is_integer(type);
            if (!context->nodes[index].valid)
                static_report(context, node, "SS-DECL-01", "invalid function return type");
        }
    }
    context->completed_passes |= STATIC_PASS_A;
    return !context->failed && context->diagnostics.count == 0;
}

/* ---------- 使用边转换，不覆盖子表达式的固有类型 ---------- */
static bool add_conversion(StaticAnalysisContext *context, StaticNodeInfo *site,
                            const AstNode *expression, StaticConversionKind kind)
{
    StaticConversion *conversion = ast_context_alloc(&context->storage, sizeof(*conversion));
    if (conversion == NULL) { context->failed = true; return false; }
    *conversion = (StaticConversion){expression, kind, NULL};
    if (site->conversions_tail == NULL) site->conversions = conversion;
    else site->conversions_tail->next = conversion;
    site->conversions_tail = conversion;
    return true;
}

static bool require_scalar(StaticAnalysisContext *context, StaticNodeInfo *site,
                            const AstNode *expression, const char *rule)
{
    const StaticNodeInfo *operand = semantic_info(context, expression);
    if (!operand->valid) return false;
    if (!semantic_is_integer(operand->type) ||
        (operand->category != STATIC_VALUE_RVALUE && operand->category != STATIC_VALUE_LVALUE)) {
        static_report(context, expression, rule, "this context requires a scalar integer value, not %s",
                      static_value_category_name(operand->category));
        return false;
    }
    if (operand->type == AST_TYPE_CHAR) return add_conversion(context, site, expression, STATIC_SEXT_I8_I32);
    if (operand->type == AST_TYPE_SHORT) return add_conversion(context, site, expression, STATIC_SEXT_I16_I32);
    if (operand->category == STATIC_VALUE_LVALUE) return add_conversion(context, site, expression, STATIC_READ_I32);
    return true;
}

static bool boundary_conversion(StaticAnalysisContext *context, StaticNodeInfo *site,
                                 const AstNode *value, AstTypeSpec destination)
{
    if (destination == AST_TYPE_CHAR) return add_conversion(context, site, value, STATIC_TRUNC_I32_I8);
    if (destination == AST_TYPE_SHORT) return add_conversion(context, site, value, STATIC_TRUNC_I32_I16);
    return destination == AST_TYPE_INT;
}

static void set_result(StaticNodeInfo *info, AstTypeSpec type, StaticValueCategory category, bool valid)
{
    info->type = type;
    info->category = category;
    info->valid = valid;
}

static int64_t signed_bits(uint32_t bits)
{
    return bits <= INT32_MAX ? (int64_t)bits : (int64_t)bits - INT64_C(4294967296);
}

static uint32_t evaluate_binary(AstBinaryOp operation, uint32_t left, uint32_t right)
{
    unsigned shift = right & 31;
    int64_t signed_left = signed_bits(left);
    int64_t signed_right = signed_bits(right);
    switch (operation) {
    case AST_BINARY_ADD: return (uint32_t)((uint64_t)left + right);
    case AST_BINARY_SUB: return left - right;
    case AST_BINARY_MUL: return (uint32_t)((uint64_t)left * right);
    case AST_BINARY_DIV: return (uint32_t)(signed_left / signed_right);
    case AST_BINARY_REM: return (uint32_t)(signed_left % signed_right);
    case AST_BINARY_SHIFT_LEFT: return (uint32_t)((uint64_t)left << shift);
    case AST_BINARY_SHIFT_RIGHT_LOGICAL: return left >> shift;
    case AST_BINARY_SHIFT_RIGHT_ARITHMETIC:
        return shift == 0 || !(left & UINT32_C(0x80000000)) ? left >> shift :
            (left >> shift) | (UINT32_MAX << (32 - shift));
    case AST_BINARY_LT: return signed_left < signed_right;
    case AST_BINARY_GT: return signed_left > signed_right;
    case AST_BINARY_LE: return signed_left <= signed_right;
    case AST_BINARY_GE: return signed_left >= signed_right;
    case AST_BINARY_EQ: return left == right;
    case AST_BINARY_NE: return left != right;
    case AST_BINARY_BIT_AND: return left & right;
    case AST_BINARY_BIT_XOR: return left ^ right;
    case AST_BINARY_BIT_OR: return left | right;
    case AST_BINARY_LOGICAL_AND: return left != 0 && right != 0;
    case AST_BINARY_LOGICAL_OR: return left != 0 || right != 0;
    }
    return 0;
}

/* ---------- 表达式事实 ---------- */
static void check_name(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const NameSymbol *symbol = context->names->index->records[index].binding.symbol;
    if (symbol == NULL) return;
    set_result(info, symbol->type, symbol->is_array ? STATIC_VALUE_ARRAY : STATIC_VALUE_LVALUE,
               semantic_info(context, symbol->declaration)->valid);
}

static void check_unary(StaticAnalysisContext *context, StaticNodeInfo *info)
{
    const AstUnaryExpr *unary = (const AstUnaryExpr *)info->node;
    const StaticNodeInfo *operand = semantic_info(context, unary->operand);
    bool modifying = unary->operation == AST_UNARY_PRE_INCREMENT || unary->operation == AST_UNARY_PRE_DECREMENT;
    bool valid;
    if (modifying && operand->valid && operand->category != STATIC_VALUE_LVALUE) {
        static_report(context, unary->operand, "SS-EXPR-07", "prefix ++/-- requires an ordinary modifiable scalar lvalue");
        set_result(info, AST_TYPE_INT, STATIC_VALUE_RVALUE, false);
        return;
    }
    valid = require_scalar(context, info, unary->operand, modifying ? "SS-EXPR-07" : "SS-EXPR-06");
    if (modifying && valid) valid = boundary_conversion(context, info, info->node, operand->type);
    set_result(info, AST_TYPE_INT, STATIC_VALUE_RVALUE, valid);
    if (!valid || modifying || !operand->constant_known) return;
    info->constant_known = true;
    switch (unary->operation) {
    case AST_UNARY_PLUS: info->constant_bits = operand->constant_bits; break;
    case AST_UNARY_NEGATE: info->constant_bits = UINT32_C(0) - operand->constant_bits; break;
    case AST_UNARY_LOGICAL_NOT: info->constant_bits = operand->constant_bits == 0; break;
    case AST_UNARY_BITWISE_NOT: info->constant_bits = ~operand->constant_bits; break;
    default: info->constant_known = false; break;
    }
}

static void check_binary(StaticAnalysisContext *context, StaticNodeInfo *info)
{
    const AstBinaryExpr *binary = (const AstBinaryExpr *)info->node;
    const StaticNodeInfo *left = semantic_info(context, binary->left);
    const StaticNodeInfo *right = semantic_info(context, binary->right);
    bool left_valid = require_scalar(context, info, binary->left, "SS-EXPR-08");
    bool right_valid = require_scalar(context, info, binary->right, "SS-EXPR-08");
    bool division = binary->operation == AST_BINARY_DIV || binary->operation == AST_BINARY_REM;
    bool valid = left_valid && right_valid;
    if (right_valid && division && right->constant_known && right->constant_bits == 0) {
        static_report(context, binary->right, "SS-EXPR-11", "division or remainder by a statically known zero");
        valid = false;
    }
    set_result(info, AST_TYPE_INT, STATIC_VALUE_RVALUE, valid);
    if (!valid || !left->constant_known) return;
    if (binary->operation == AST_BINARY_LOGICAL_AND && left->constant_bits == 0) {
        info->constant_known = true;
        info->constant_bits = 0;
    } else if (binary->operation == AST_BINARY_LOGICAL_OR && left->constant_bits != 0) {
        info->constant_known = true;
        info->constant_bits = 1;
    } else if (right->constant_known) {
        info->constant_known = true;
        info->constant_bits = evaluate_binary(binary->operation, left->constant_bits, right->constant_bits);
    }
}

static void check_subscript(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const AstArraySubscriptExpr *subscript = (const AstArraySubscriptExpr *)info->node;
    const NameSymbol *symbol = context->names->index->records[index].binding.symbol;
    bool valid = require_scalar(context, info, subscript->index, "SS-EXPR-04");
    if (symbol == NULL) return;
    if (!symbol->is_array) {
        static_report(context, info->node, "SS-EXPR-04", "'%s' is not an array", symbol->name);
        valid = false;
    }
    set_result(info, symbol->type, STATIC_VALUE_LVALUE, valid && semantic_info(context, symbol->declaration)->valid);
}

static void check_call(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const AstCallExpr *call = (const AstCallExpr *)info->node;
    const NameSymbol *symbol = context->names->index->records[index].binding.symbol;
    const AstNodeListItem *argument;
    const AstNodeListItem *parameter;
    bool valid = true;
    if (symbol == NULL) return;
    if (call->arguments->count != symbol->parameters->count) {
        static_report(context, info->node, "SS-EXPR-09", "function '%s' expects %zu arguments, got %zu",
                      symbol->name, symbol->parameters->count, call->arguments->count);
        valid = false;
    }
    parameter = symbol->parameters->head;
    for (argument = call->arguments->head; argument != NULL; argument = argument->next) {
        const StaticNodeInfo *actual = semantic_info(context, argument->node);
        if (parameter != NULL) {
            const AstParamDecl *formal = (const AstParamDecl *)parameter->node;
            if (formal->parameter_kind == AST_PARAM_ARRAY) {
                if (actual->valid && (actual->category != STATIC_VALUE_ARRAY || actual->type != formal->type)) {
                    static_report(context, argument->node, "SS-EXPR-09", "array argument requires the same element type as its parameter");
                    valid = false;
                } else if (actual->valid) {
                    const AstNode *base = argument->node;
                    const NameBinding *binding;
                    while (base->kind == AST_PAREN_EXPR) base = ((const AstParenExpr *)base)->expression;
                    binding = name_binding_find(context->names, base);
                    if (!add_conversion(context, info, argument->node,
                        binding->symbol->storage == NAME_PARAMETER ? STATIC_ARRAY_FORWARD : STATIC_ARRAY_ADDRESS)) valid = false;
                } else valid = false;
            } else {
                bool scalar = require_scalar(context, info, argument->node, "SS-EXPR-09");
                if (!scalar || !boundary_conversion(context, info, argument->node, formal->type)) valid = false;
            }
            parameter = parameter->next;
        } else if (!actual->valid) valid = false;
    }
    set_result(info, symbol->type, symbol->type == AST_TYPE_VOID ? STATIC_VALUE_NONE : STATIC_VALUE_RVALUE, valid);
}

static void check_address(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const AstMmioAddress *address = (const AstMmioAddress *)info->node;
    const NameBinding *binding = &context->names->index->records[index].binding;
    set_result(info, AST_TYPE_INT, STATIC_VALUE_ADDRESS, true);
    if (address->address_kind == AST_MMIO_INTEGER_ADDRESS) {
        const StaticNodeInfo *integer = semantic_info(context, (const AstNode *)address->value.integer);
        info->valid = integer->valid;
        info->address_known = integer->valid;
        info->address_bits = integer->constant_bits;
    } else if (binding->port != NULL) {
        info->address_known = true;
        info->address_bits = binding->port->address;
    } else if (binding->symbol != NULL) {
        const NameSymbol *symbol = binding->symbol;
        if (symbol->is_array || symbol->type != AST_TYPE_INT) {
            static_report(context, info->node, "SS-MMIO-01", "dynamic $ address requires an ordinary int scalar object");
            info->valid = false;
        } else {
            info->valid = semantic_info(context, symbol->declaration)->valid;
            if (info->valid) add_conversion(context, info, info->node, STATIC_READ_I32);
        }
    } else info->valid = false;
}

static void check_assignment(StaticAnalysisContext *context, StaticNodeInfo *info)
{
    const AstAssignStmt *assignment = (const AstAssignStmt *)info->node;
    const StaticNodeInfo *target = semantic_info(context, assignment->target);
    bool valid = require_scalar(context, info, assignment->value, "SS-STMT-01");
    if (!target->valid) valid = false;
    else if (target->category != STATIC_VALUE_LVALUE && target->category != STATIC_VALUE_MMIO_LOCATION) {
        static_report(context, assignment->target, "SS-STMT-01", "assignment requires a modifiable scalar lvalue or $ write location");
        valid = false;
    } else if (valid) {
        valid = target->category == STATIC_VALUE_MMIO_LOCATION ?
            add_conversion(context, info, assignment->value, STATIC_VOLATILE_LOW16) :
            boundary_conversion(context, info, assignment->value, target->type);
    }
    set_result(info, AST_TYPE_VOID, STATIC_VALUE_NONE, valid);
}

static void check_return(StaticAnalysisContext *context, size_t index)
{
    StaticNodeInfo *info = &context->nodes[index];
    const AstReturnStmt *statement = (const AstReturnStmt *)info->node;
    size_t function = context->names->index->records[index].function;
    AstTypeSpec type;
    bool valid = true;
    if (function == SIZE_MAX) {
        static_report(context, info->node, "SS-STMT-04", "return is outside a function");
        return;
    }
    type = semantic_function_type(context->nodes[function].node);
    if ((type == AST_TYPE_VOID) != (statement->expression == NULL)) {
        static_report(context, info->node, "SS-STMT-04", "return form does not match the function return type");
        valid = false;
    } else if (statement->expression != NULL) {
        valid = require_scalar(context, info, statement->expression, "SS-STMT-04");
        if (valid) valid = boundary_conversion(context, info, statement->expression, type);
    }
    set_result(info, AST_TYPE_VOID, STATIC_VALUE_NONE, valid);
}

bool static_check_pass_b(StaticAnalysisContext *context)
{
    size_t position;
    if (context == NULL || context->failed || !(context->completed_passes & STATIC_PASS_A)) return false;
    if (context->completed_passes & STATIC_PASS_B) return context->diagnostics.count == 0;
    position = context->node_count;
    while (position != 0 && !context->failed) {
        size_t index = --position;
        StaticNodeInfo *info = &context->nodes[index];
        const AstNode *node = info->node;
        switch (node->kind) {
        case AST_NAME_EXPR: check_name(context, index); break;
        case AST_UNARY_EXPR: check_unary(context, info); break;
        case AST_BINARY_EXPR: check_binary(context, info); break;
        case AST_ARRAY_SUBSCRIPT_EXPR: check_subscript(context, index); break;
        case AST_CALL_EXPR: check_call(context, index); break;
        case AST_PAREN_EXPR: {
            const StaticNodeInfo *child = semantic_info(context, ((const AstParenExpr *)node)->expression);
            set_result(info, child->type, child->category, child->valid);
            info->constant_known = child->constant_known;
            info->constant_bits = child->constant_bits;
            break;
        }
        case AST_MMIO_ADDRESS: check_address(context, index); break;
        case AST_MMIO_READ_EXPR: case AST_MMIO_LOCATION: {
            const AstMmioAddress *address = node->kind == AST_MMIO_READ_EXPR ?
                ((const AstMmioReadExpr *)node)->address : ((const AstMmioLocation *)node)->address;
            const StaticNodeInfo *address_info = semantic_info(context, (const AstNode *)address);
            set_result(info, AST_TYPE_INT, node->kind == AST_MMIO_READ_EXPR ? STATIC_VALUE_RVALUE : STATIC_VALUE_MMIO_LOCATION,
                       address_info->valid);
            info->volatile_access = true;
            info->address_known = address_info->address_known;
            info->address_bits = address_info->address_bits;
            break;
        }
        case AST_ASSIGN_STMT: check_assignment(context, info); break;
        case AST_RETURN_STMT: check_return(context, index); break;
        case AST_EXPR_STMT: {
            const AstNode *expression = ((const AstExprStmt *)node)->expression;
            const StaticNodeInfo *value = semantic_info(context, expression);
            bool valid = value->valid;
            if (valid && value->category != STATIC_VALUE_NONE)
                valid = require_scalar(context, info, expression, "SS-EXPR-10");
            set_result(info, AST_TYPE_VOID, STATIC_VALUE_NONE, valid);
            break;
        }
        case AST_IF_STMT: case AST_WHILE_STMT: {
            const AstNode *condition = node->kind == AST_IF_STMT ?
                ((const AstIfStmt *)node)->condition : ((const AstWhileStmt *)node)->condition;
            bool valid = require_scalar(context, info, condition, "SS-STMT-02");
            set_result(info, AST_TYPE_VOID, STATIC_VALUE_NONE, valid);
            break;
        }
        case AST_TRANSLATION_UNIT: case AST_EMPTY_STMT: case AST_COMPOUND_STMT:
        case AST_BREAK_STMT: case AST_CONTINUE_STMT:
            set_result(info, AST_TYPE_VOID, STATIC_VALUE_NONE, true); break;
        default: break; /* 声明与字面量由 Pass A 保留。 */
        }
    }
    context->completed_passes |= STATIC_PASS_B;
    return !context->failed && context->diagnostics.count == 0;
}

bool static_analysis_run(StaticAnalysisContext *context)
{
    if (context == NULL || context->nodes == NULL) return false;
    (void)static_check_pass_a(context);
    if (context->failed) return false;
    (void)static_check_pass_b(context);
    if (context->failed) return false;
    (void)static_check_pass_c(context);
    if (context->failed) return false;
    (void)static_check_mmio(context);
    return !context->failed && context->diagnostics.count == 0 && name_diagnostic_count(context->names) == 0;
}
