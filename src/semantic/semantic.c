/**
 * 静态语义公共设施
 *
 * 诊断使用独立 arena；树索引用显式工作栈建立先序数组和指针哈希表。
 * 逆序扫描先序数组即可保证子节点先于父节点，不消耗与表达式深度成正比的 C 栈。
 */
#include "semantic_internal.h"
#include <stdlib.h>
#include <string.h>

/* ---------- 带规则编号的诊断 ---------- */
bool semantic_report_v(AstContext *storage, SemanticDiagnostics *diagnostics,
                        SourceSpan span, const char *rule, const char *format, va_list args)
{
    va_list copy;
    int length;
    char *message;
    SemanticDiagnostic *diagnostic;
    va_copy(copy, args);
    length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length < 0 || diagnostics->count == SIZE_MAX) { storage->failed = true; return false; }
    message = ast_context_alloc(storage, (size_t)length + 1);
    diagnostic = ast_context_alloc(storage, sizeof(*diagnostic));
    if (message == NULL || diagnostic == NULL) return false;
    va_copy(copy, args);
    if (vsnprintf(message, (size_t)length + 1, format, copy) != length) {
        va_end(copy); storage->failed = true; return false;
    }
    va_end(copy);
    *diagnostic = (SemanticDiagnostic){span, rule, message, NULL};
    if (diagnostics->tail == NULL) diagnostics->head = diagnostic;
    else diagnostics->tail->next = diagnostic;
    diagnostics->tail = diagnostic;
    diagnostics->count++;
    return true;
}

bool semantic_report(AstContext *storage, SemanticDiagnostics *diagnostics,
                      SourceSpan span, const char *rule, const char *format, ...)
{
    bool result;
    va_list args;
    va_start(args, format);
    result = semantic_report_v(storage, diagnostics, span, rule, format, args);
    va_end(args);
    return result;
}

void static_report(StaticAnalysisContext *context, const AstNode *node,
                    const char *rule, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    if (!semantic_report_v(&context->storage, &context->diagnostics,
                           node->span, rule, format, args)) context->failed = true;
    va_end(args);
}

bool semantic_diagnostics_print(FILE *stream, const AstContext *ast,
                                const SemanticDiagnostics *diagnostics)
{
    const SemanticDiagnostic *diagnostic;
    if (stream == NULL || ast == NULL || diagnostics == NULL) return false;
    for (diagnostic = diagnostics->head; diagnostic != NULL; diagnostic = diagnostic->next) {
        const char *name = source_file_name(&ast->source_files, diagnostic->span.file);
        if (fprintf(stream, "%s:%u:%u: error [%s]: %s\n", name == NULL ? "<unknown>" : name,
                    diagnostic->span.begin.line, diagnostic->span.begin.column,
                    diagnostic->rule, diagnostic->message) < 0) return false;
    }
    return !ferror(stream);
}

/* ---------- 无递归树索引 ---------- */
typedef struct IndexStack { SemanticRecord *items; size_t count; size_t capacity; } IndexStack;

static bool record_push(SemanticRecord **items, size_t *count, size_t *capacity,
                         SemanticRecord record)
{
    if (*count == *capacity) {
        size_t next_capacity = *capacity == 0 ? 64 : *capacity;
        SemanticRecord *next;
        if (*capacity != 0) {
            if (*capacity > SIZE_MAX / 2) return false;
            next_capacity *= 2;
        }
        if (next_capacity > SIZE_MAX / sizeof(**items)) return false;
        next = realloc(*items, next_capacity * sizeof(**items));
        if (next == NULL) return false;
        *items = next;
        *capacity = next_capacity;
    }
    (*items)[(*count)++] = record;
    return true;
}

static bool index_child(IndexStack *stack, const AstNode *node, size_t parent,
                         size_t function, size_t loop)
{
    SemanticRecord record = {{node, NULL, NULL}, parent, function, loop};
    return node != NULL && record_push(&stack->items, &stack->count, &stack->capacity, record);
}

static bool index_list(IndexStack *stack, const AstNodeList *list, size_t parent,
                        size_t function, size_t loop)
{
    const AstNodeListItem *item;
    size_t count = 0;
    if (list == NULL) return false;
    for (item = list->head; item != NULL; item = item->next) {
        if (!index_child(stack, item->node, parent, function, loop)) return false;
        count++;
    }
    return count == list->count;
}

static bool index_children(IndexStack *stack, const AstNode *node,
                            size_t parent, size_t function, size_t loop)
{
#define CHILD(value) index_child(stack, (const AstNode *)(value), parent, function, loop)
#define LIST(value) index_list(stack, value, parent, function, loop)
    switch (node->kind) {
    case AST_TRANSLATION_UNIT: return LIST(((const AstTranslationUnit *)node)->declarations);
    case AST_ARRAY_DECL: return CHILD(((const AstArrayDecl *)node)->length);
    case AST_PARAM_DECL: {
        const AstParamDecl *parameter = (const AstParamDecl *)node;
        return parameter->parameter_kind == AST_PARAM_SCALAR || CHILD(parameter->length);
    }
    case AST_FUNCTION_DECL: return LIST(((const AstFunctionDecl *)node)->parameters);
    case AST_FUNCTION_DEF: {
        const AstFunctionDef *definition = (const AstFunctionDef *)node;
        return LIST(definition->parameters) && CHILD(definition->body);
    }
    case AST_COMPOUND_STMT: {
        const AstCompoundStmt *compound = (const AstCompoundStmt *)node;
        return LIST(compound->declarations) && LIST(compound->statements);
    }
    case AST_EXPR_STMT: return CHILD(((const AstExprStmt *)node)->expression);
    case AST_ASSIGN_STMT: {
        const AstAssignStmt *assignment = (const AstAssignStmt *)node;
        return CHILD(assignment->target) && CHILD(assignment->value);
    }
    case AST_IF_STMT: {
        const AstIfStmt *selection = (const AstIfStmt *)node;
        return CHILD(selection->condition) && CHILD(selection->then_branch) &&
            (selection->else_branch == NULL || CHILD(selection->else_branch));
    }
    case AST_WHILE_STMT: {
        const AstWhileStmt *iteration = (const AstWhileStmt *)node;
        return CHILD(iteration->condition) && CHILD(iteration->body);
    }
    case AST_RETURN_STMT: {
        const AstReturnStmt *statement = (const AstReturnStmt *)node;
        return statement->expression == NULL || CHILD(statement->expression);
    }
    case AST_PAREN_EXPR: return CHILD(((const AstParenExpr *)node)->expression);
    case AST_UNARY_EXPR: return CHILD(((const AstUnaryExpr *)node)->operand);
    case AST_BINARY_EXPR: {
        const AstBinaryExpr *binary = (const AstBinaryExpr *)node;
        return CHILD(binary->left) && CHILD(binary->right);
    }
    case AST_ARRAY_SUBSCRIPT_EXPR: return CHILD(((const AstArraySubscriptExpr *)node)->index);
    case AST_CALL_EXPR: return LIST(((const AstCallExpr *)node)->arguments);
    case AST_MMIO_ADDRESS: {
        const AstMmioAddress *address = (const AstMmioAddress *)node;
        return address->address_kind == AST_MMIO_NAME_ADDRESS || CHILD(address->value.integer);
    }
    case AST_MMIO_READ_EXPR: return CHILD(((const AstMmioReadExpr *)node)->address);
    case AST_MMIO_LOCATION: return CHILD(((const AstMmioLocation *)node)->address);
    case AST_VAR_DECL: case AST_EMPTY_STMT: case AST_BREAK_STMT: case AST_CONTINUE_STMT:
    case AST_INTEGER_EXPR: case AST_NAME_EXPR: return true;
    }
    return false;
#undef CHILD
#undef LIST
}

static size_t pointer_hash(const AstNode *node)
{
    uintptr_t value = (uintptr_t)node;
    return (size_t)((value >> 4) ^ (value >> 13));
}

bool semantic_index_build(SemanticIndex *index, const AstNode *root)
{
    IndexStack stack = {0};
    bool success = false;
    size_t slot_count = 64;
    size_t position;
    if (!index_child(&stack, root, SIZE_MAX, SIZE_MAX, SIZE_MAX)) goto cleanup;
    while (stack.count != 0) {
        SemanticRecord record = stack.items[--stack.count];
        const AstNode *node = record.binding.node;
        size_t id = index->count;
        size_t first = stack.count;
        size_t last;
        size_t function = record.function;
        size_t loop = record.loop;
        if (!record_push(&index->records, &index->count, &index->capacity, record)) goto cleanup;
        if (node->kind == AST_FUNCTION_DECL || node->kind == AST_FUNCTION_DEF) {
            function = id;
            loop = SIZE_MAX;
        }
        if (node->kind == AST_WHILE_STMT) loop = id;
        if (!index_children(&stack, node, id, function, loop)) goto cleanup;
        last = stack.count;
        while (first < last && first < --last) {
            SemanticRecord saved = stack.items[first];
            stack.items[first++] = stack.items[last];
            stack.items[last] = saved;
        }
    }
    if (index->count > SIZE_MAX / 2) goto cleanup;
    while (slot_count < index->count * 2) {
        if (slot_count > SIZE_MAX / 2) goto cleanup;
        slot_count *= 2;
    }
    if (slot_count > SIZE_MAX / sizeof(*index->slots)) goto cleanup;
    index->slots = calloc(slot_count, sizeof(*index->slots));
    if (index->slots == NULL) goto cleanup;
    index->slot_count = slot_count;
    for (position = 0; position < index->count; position++) {
        const AstNode *node = index->records[position].binding.node;
        size_t slot = pointer_hash(node) & (slot_count - 1);
        while (index->slots[slot] != 0) {
            if (index->records[index->slots[slot] - 1].binding.node == node) goto cleanup;
            slot = (slot + 1) & (slot_count - 1);
        }
        index->slots[slot] = position + 1;
    }
    success = true;
cleanup:
    free(stack.items);
    return success;
}

void semantic_index_destroy(SemanticIndex *index)
{
    if (index == NULL) return;
    free(index->records);
    free(index->slots);
    memset(index, 0, sizeof(*index));
}

size_t semantic_index_find(const SemanticIndex *index, const AstNode *node)
{
    size_t slot;
    if (index == NULL || node == NULL || index->slot_count == 0) return SIZE_MAX;
    slot = pointer_hash(node) & (index->slot_count - 1);
    while (index->slots[slot] != 0) {
        size_t id = index->slots[slot] - 1;
        if (index->records[id].binding.node == node) return id;
        slot = (slot + 1) & (index->slot_count - 1);
    }
    return SIZE_MAX;
}

/* ---------- 共享的声明事实 ---------- */
bool semantic_is_integer(AstTypeSpec type)
{
    return type == AST_TYPE_CHAR || type == AST_TYPE_SHORT || type == AST_TYPE_INT;
}

unsigned semantic_type_width(AstTypeSpec type)
{
    return type == AST_TYPE_CHAR ? 1 : type == AST_TYPE_SHORT ? 2 : type == AST_TYPE_INT ? 4 : 0;
}

bool semantic_is_interrupt(const char *name)
{
    return strcmp(name, "interruptServer0") == 0 || strcmp(name, "interruptServer1") == 0;
}

const AstNodeList *semantic_parameters(const AstNode *node)
{
    return node->kind == AST_FUNCTION_DECL ? ((const AstFunctionDecl *)node)->parameters :
        ((const AstFunctionDef *)node)->parameters;
}

AstTypeSpec semantic_function_type(const AstNode *node)
{
    return node->kind == AST_FUNCTION_DECL ? ((const AstFunctionDecl *)node)->return_type :
        ((const AstFunctionDef *)node)->return_type;
}

const char *semantic_function_name(const AstNode *node)
{
    return node->kind == AST_FUNCTION_DECL ? ((const AstFunctionDecl *)node)->name :
        ((const AstFunctionDef *)node)->name;
}

StaticNodeInfo *semantic_info(StaticAnalysisContext *context, const AstNode *node)
{
    size_t id = semantic_index_find(context->names->index, node);
    return id == SIZE_MAX ? NULL : &context->nodes[id];
}

bool semantic_is_statement(AstNodeKind kind)
{
    return kind >= AST_EMPTY_STMT && kind <= AST_RETURN_STMT;
}
