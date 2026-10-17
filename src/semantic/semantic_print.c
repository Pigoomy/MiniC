/**
 * MiniC 静态语义的可观察文本输出
 *
 * 节点编号为稳定先序编号，符号编号按首次声明顺序分配；不打印指针或目标地址布局。
 * 转换单独列出父节点/被使用节点，避免把声明为 short 的对象误显示成 int 对象。
 */
#include "semantic_internal.h"
#include "symbol_print.h"
#include "type_print.h"
#include <inttypes.h>

static bool print_position(FILE *stream, const AstNode *node)
{
    return fprintf(stream, "%u:%u", node->span.begin.line, node->span.begin.column) >= 0;
}

bool symbol_print(FILE *stream, const AstContext *ast, const NameResolutionContext *context)
{
    const NameSymbol *symbol;
    if (stream == NULL || ast == NULL || context == NULL || context->ast != ast) return false;
    for (symbol = context->symbols; symbol != NULL; symbol = symbol->next) {
        if (fprintf(stream, "s%zu %s %s type=%s array=%s scope=", symbol->id,
            symbol->kind == NAME_FUNCTION ? "function" : "object", symbol->name,
            ast_type_spec_name(symbol->type), symbol->is_array ? "yes" : "no") < 0) return false;
        if (symbol->scope == SIZE_MAX) { if (fputs("global", stream) == EOF) return false; }
        else if (fprintf(stream, "n%zu", symbol->scope) < 0) return false;
        if (symbol->kind == NAME_FUNCTION && fprintf(stream, " parameters=%zu definitions=%zu",
            symbol->parameters->count, symbol->definition_count) < 0) return false;
        if (fputs(" at=", stream) == EOF || !print_position(stream, symbol->declaration) || fputc('\n', stream) == EOF) return false;
    }
    return !ferror(stream);
}

bool binding_print(FILE *stream, const NameResolutionContext *context)
{
    size_t index;
    if (stream == NULL || context == NULL || context->index == NULL) return false;
    for (index = 0; index < context->index->count; index++) {
        const NameBinding *binding = &context->index->records[index].binding;
        if (binding->symbol == NULL && binding->port == NULL) continue;
        if (fprintf(stream, "n%zu %s at=", index, ast_node_kind_name(binding->node->kind)) < 0 ||
            !print_position(stream, binding->node)) return false;
        if (binding->symbol != NULL) {
            if (fprintf(stream, " -> s%zu %s\n", binding->symbol->id, binding->symbol->name) < 0) return false;
        } else if (fprintf(stream, " -> port %s 0x%08" PRIx32 "\n", binding->port->name, binding->port->address) < 0) return false;
    }
    return !ferror(stream);
}

bool type_annotations_print(FILE *stream, const StaticAnalysisContext *context)
{
    size_t index;
    if (stream == NULL || context == NULL || !(context->completed_passes & STATIC_PASS_B)) return false;
    for (index = 0; index < context->node_count; index++) {
        const StaticNodeInfo *info = &context->nodes[index];
        const StaticConversion *conversion;
        if (fprintf(stream, "n%zu %s type=%s category=%s valid=%s", index,
            ast_node_kind_name(info->node->kind), ast_type_spec_name(info->type),
            static_value_category_name(info->category), info->valid ? "yes" : "no") < 0) return false;
        if (info->constant_known && fprintf(stream, " constant=0x%08" PRIx32, info->constant_bits) < 0) return false;
        if (info->object_bytes != 0 && fprintf(stream, " bytes=%" PRIu64 " zero-init=%s",
            info->object_bytes, info->zero_initialized ? "yes" : "no") < 0) return false;
        if (info->array_length != 0 && fprintf(stream, " length=%" PRIu32, info->array_length) < 0) return false;
        if (info->volatile_access && fputs(" volatile16=yes", stream) == EOF) return false;
        if (info->address_known && fprintf(stream, " address=0x%08" PRIx32, info->address_bits) < 0) return false;
        if (fputc('\n', stream) == EOF) return false;
        for (conversion = info->conversions; conversion != NULL; conversion = conversion->next) {
            size_t operand = semantic_index_find(context->names->index, conversion->expression);
            if (fprintf(stream, "  use n%zu: %s\n", operand, static_conversion_name(conversion->kind)) < 0) return false;
        }
    }
    return !ferror(stream);
}

bool flow_summaries_print(FILE *stream, const StaticAnalysisContext *context)
{
    size_t index;
    if (stream == NULL || context == NULL || !(context->completed_passes & STATIC_PASS_C)) return false;
    for (index = 0; index < context->node_count; index++) {
        const StaticNodeInfo *info = &context->nodes[index];
        if (!info->flow.available) continue;
        if (fprintf(stream, "n%zu %s fallthrough=%s break=%s continue=%s return=%s implicit-retvoid=%s\n",
            index, ast_node_kind_name(info->node->kind), info->flow.can_fallthrough ? "yes" : "no",
            info->flow.can_break ? "yes" : "no", info->flow.can_continue ? "yes" : "no",
            info->flow.can_return ? "yes" : "no", info->implicit_retvoid ? "yes" : "no") < 0) return false;
    }
    return !ferror(stream);
}
