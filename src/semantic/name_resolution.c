/**
 * MiniC 名字解析
 *
 * 先序索引保持源码声明顺序；未到达的全局声明不会提前进入环境。
 * 函数在处理自身签名时即进入函数空间，因此递归合法，前向调用仍须原型。
 */
#include "semantic_internal.h"
#include <stdlib.h>
#include <string.h>

struct NameTable { NameSymbol **slots; size_t count; size_t capacity; };

/* ---------- 作用域/命名空间哈希表 ---------- */
static size_t name_hash(const char *name, size_t scope, NameSymbolKind kind)
{
    uint64_t value = UINT64_C(1469598103934665603);
    const unsigned char *character = (const unsigned char *)name;
    while (*character != 0) { value ^= *character++; value *= UINT64_C(1099511628211); }
    value ^= (uint64_t)scope;
    value *= UINT64_C(1099511628211);
    return (size_t)(value ^ (uint64_t)kind);
}

static NameSymbol *table_find(const NameTable *table, const char *name,
                              size_t scope, NameSymbolKind kind)
{
    size_t slot;
    if (table->capacity == 0) return NULL;
    slot = name_hash(name, scope, kind) & (table->capacity - 1);
    while (table->slots[slot] != NULL) {
        NameSymbol *symbol = table->slots[slot];
        if (symbol->scope == scope && symbol->kind == kind && strcmp(symbol->name, name) == 0) return symbol;
        slot = (slot + 1) & (table->capacity - 1);
    }
    return NULL;
}

static bool table_insert(NameTable *table, NameSymbol *symbol)
{
    size_t slot;
    if (table->count >= table->capacity / 2) {
        size_t capacity = table->capacity == 0 ? 32 : table->capacity;
        NameSymbol **slots;
        size_t index;
        if (table->capacity != 0) {
            if (capacity > SIZE_MAX / 2) return false;
            capacity *= 2;
        }
        if (capacity > SIZE_MAX / sizeof(*slots)) return false;
        slots = calloc(capacity, sizeof(*slots));
        if (slots == NULL) return false;
        for (index = 0; index < table->capacity; index++) {
            NameSymbol *existing = table->slots[index];
            if (existing == NULL) continue;
            slot = name_hash(existing->name, existing->scope, existing->kind) & (capacity - 1);
            while (slots[slot] != NULL) slot = (slot + 1) & (capacity - 1);
            slots[slot] = existing;
        }
        free(table->slots);
        table->slots = slots;
        table->capacity = capacity;
    }
    slot = name_hash(symbol->name, symbol->scope, symbol->kind) & (table->capacity - 1);
    while (table->slots[slot] != NULL) slot = (slot + 1) & (table->capacity - 1);
    table->slots[slot] = symbol;
    table->count++;
    return true;
}

static void name_report(NameResolutionContext *context, const AstNode *node,
                         const char *rule, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    if (!semantic_report_v(&context->storage, &context->diagnostics,
                           node->span, rule, format, args)) context->failed = true;
    va_end(args);
}

static void check_reserved(NameResolutionContext *context, const AstNode *node, const char *name)
{
    if (port_catalog_find_name(context->ports, name) != NULL)
        name_report(context, node, "SS-NAME-04", "'%s' is reserved by the port catalog", name);
}

static NameSymbol *new_symbol(NameResolutionContext *context, const AstNode *node,
                               const char *name, size_t scope, NameSymbolKind kind)
{
    NameSymbol *symbol;
    if (context->symbol_count == SIZE_MAX) { context->failed = true; return NULL; }
    symbol = ast_context_alloc(&context->storage, sizeof(*symbol));
    if (symbol == NULL) { context->failed = true; return NULL; }
    memset(symbol, 0, sizeof(*symbol));
    symbol->id = context->symbol_count;
    symbol->name = name;
    symbol->scope = scope;
    symbol->kind = kind;
    symbol->declaration = node;
    if (!table_insert(context->table, symbol)) { context->failed = true; return NULL; }
    if (context->symbols_tail == NULL) context->symbols = symbol;
    else context->symbols_tail->next = symbol;
    context->symbols_tail = symbol;
    context->symbol_count++;
    return symbol;
}

static bool compatible_signature(const NameSymbol *symbol, const AstNode *node)
{
    const AstNodeList *parameters = semantic_parameters(node);
    const AstNodeListItem *first = symbol->parameters->head;
    const AstNodeListItem *second = parameters->head;
    if (symbol->type != semantic_function_type(node) || symbol->parameters->count != parameters->count) return false;
    while (first != NULL && second != NULL) {
        const AstParamDecl *left = (const AstParamDecl *)first->node;
        const AstParamDecl *right = (const AstParamDecl *)second->node;
        if (left->type != right->type || left->parameter_kind != right->parameter_kind) return false;
        first = first->next;
        second = second->next;
    }
    return true;
}

static void declare_function(NameResolutionContext *context, SemanticRecord *record)
{
    const AstNode *node = record->binding.node;
    const char *name = semantic_function_name(node);
    NameSymbol *symbol = table_find(context->table, name, SIZE_MAX, NAME_FUNCTION);
    check_reserved(context, node, name);
    if (symbol == NULL) {
        symbol = new_symbol(context, node, name, SIZE_MAX, NAME_FUNCTION);
        if (symbol == NULL) return;
        symbol->type = semantic_function_type(node);
        symbol->parameters = semantic_parameters(node);
        symbol->storage = NAME_GLOBAL;
    } else if (!compatible_signature(symbol, node)) {
        name_report(context, node, "SS-NAME-03", "incompatible declaration of function '%s'", name);
    }
    if (node->kind == AST_FUNCTION_DEF) {
        if (symbol->definition_count != 0)
            name_report(context, node, "SS-NAME-03", "function '%s' is defined more than once", name);
        if (symbol->definition == NULL) symbol->definition = (const AstFunctionDef *)node;
        if (symbol->definition_count == SIZE_MAX) context->failed = true;
        else symbol->definition_count++;
    }
    record->binding.symbol = symbol;
}

static void declare_object(NameResolutionContext *context, SemanticRecord *record)
{
    const AstNode *node = record->binding.node;
    const char *name;
    AstTypeSpec type;
    bool array = false;
    NameSymbol *symbol;
    if (node->kind == AST_VAR_DECL) {
        name = ((const AstVarDecl *)node)->name;
        type = ((const AstVarDecl *)node)->type;
    } else if (node->kind == AST_ARRAY_DECL) {
        name = ((const AstArrayDecl *)node)->name;
        type = ((const AstArrayDecl *)node)->type;
        array = true;
    } else {
        const AstParamDecl *parameter = (const AstParamDecl *)node;
        name = parameter->name;
        type = parameter->type;
        array = parameter->parameter_kind == AST_PARAM_ARRAY;
    }
    check_reserved(context, node, name);
    symbol = table_find(context->table, name, record->function, NAME_OBJECT);
    if (symbol != NULL) {
        name_report(context, node, "SS-NAME-02", "duplicate object '%s' in the same scope", name);
    } else {
        symbol = new_symbol(context, node, name, record->function, NAME_OBJECT);
        if (symbol == NULL) return;
        symbol->type = type;
        symbol->is_array = array;
        symbol->storage = node->kind == AST_PARAM_DECL ? NAME_PARAMETER :
            record->function == SIZE_MAX ? NAME_GLOBAL : NAME_LOCAL;
    }
    record->binding.symbol = symbol;
}

static void bind_object(NameResolutionContext *context, SemanticRecord *record, const char *name)
{
    NameSymbol *symbol = table_find(context->table, name, record->function, NAME_OBJECT);
    if (symbol == NULL && record->function != SIZE_MAX)
        symbol = table_find(context->table, name, SIZE_MAX, NAME_OBJECT);
    if (symbol == NULL)
        name_report(context, record->binding.node, "SS-NAME-01", "object '%s' is not visible at this point", name);
    record->binding.symbol = symbol;
}

/* ---------- 生命周期与公开查询 ---------- */
bool name_resolution_context_init(NameResolutionContext *context, size_t block_size)
{
    if (context == NULL) return false;
    memset(context, 0, sizeof(*context));
    return ast_context_init(&context->storage, block_size);
}

void name_resolution_context_destroy(NameResolutionContext *context)
{
    if (context == NULL) return;
    semantic_index_destroy(context->index);
    free(context->index);
    if (context->table != NULL) { free(context->table->slots); free(context->table); }
    ast_context_destroy(&context->storage);
    memset(context, 0, sizeof(*context));
}

bool name_resolution_run(NameResolutionContext *context, const AstContext *ast,
                         const PortCatalog *ports)
{
    size_t index;
    if (context == NULL || ast == NULL || ast->failed || ast->root == NULL ||
        ast->root->kind != AST_TRANSLATION_UNIT) return false;
    if (context->ran) return context->ast == ast && context->ports == ports &&
        !context->failed && context->diagnostics.count == 0;
    context->ast = ast;
    context->ports = ports;
    context->ran = true;
    context->index = calloc(1, sizeof(*context->index));
    context->table = calloc(1, sizeof(*context->table));
    if (context->index == NULL || context->table == NULL ||
        !semantic_index_build(context->index, ast->root)) { context->failed = true; return false; }
    for (index = 0; index < context->index->count && !context->failed; index++) {
        SemanticRecord *record = &context->index->records[index];
        const AstNode *node = record->binding.node;
        switch (node->kind) {
        case AST_VAR_DECL: case AST_ARRAY_DECL: case AST_PARAM_DECL: declare_object(context, record); break;
        case AST_FUNCTION_DECL: case AST_FUNCTION_DEF: declare_function(context, record); break;
        case AST_NAME_EXPR: bind_object(context, record, ((const AstNameExpr *)node)->name); break;
        case AST_ARRAY_SUBSCRIPT_EXPR: bind_object(context, record, ((const AstArraySubscriptExpr *)node)->name); break;
        case AST_CALL_EXPR: {
            const char *name = ((const AstCallExpr *)node)->name;
            record->binding.symbol = table_find(context->table, name, SIZE_MAX, NAME_FUNCTION);
            if (record->binding.symbol == NULL)
                name_report(context, node, "SS-NAME-01", "function '%s' needs a preceding prototype or definition", name);
            break;
        }
        case AST_MMIO_ADDRESS: {
            const AstMmioAddress *address = (const AstMmioAddress *)node;
            if (address->address_kind == AST_MMIO_NAME_ADDRESS) {
                record->binding.port = port_catalog_find_name(ports, address->value.name);
                if (record->binding.port == NULL) bind_object(context, record, address->value.name);
            }
            break;
        }
        default: break;
        }
    }
    return !context->failed && context->diagnostics.count == 0;
}

const NameBinding *name_binding_find(const NameResolutionContext *context, const AstNode *node)
{
    size_t id;
    if (context == NULL) return NULL;
    id = semantic_index_find(context->index, node);
    return id == SIZE_MAX ? NULL : &context->index->records[id].binding;
}

size_t name_diagnostic_count(const NameResolutionContext *context)
{
    return context == NULL ? 0 : context->diagnostics.count;
}

bool name_diagnostics_print(FILE *stream, const AstContext *ast,
                             const NameResolutionContext *context)
{
    return context != NULL && semantic_diagnostics_print(stream, ast, &context->diagnostics);
}
