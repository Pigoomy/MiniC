/**
 * AST 的 Graphviz DOT 输出
 *
 * 使用共享的非递归先序遍历，节点编号与源码顺序确定，不输出指针地址。
 * 源文件名、节点属性和引号均经统一转义，不能注入额外 DOT 节点或边。
 */
#include "ast_dot.h"
#include "ast_internal.h"

typedef struct DotState { FILE *stream; const AstContext *context; } DotState;

static bool print_node(const AstWalkEntry *entry, size_t id, void *user)
{
    DotState *state = user;
    FILE *stream = state->stream;
    if (fprintf(stream, "  n%zu [label=\"", id) < 0 ||
        !ast_write_description(stream, entry->node, true) ||
        fputs("\\n", stream) == EOF ||
        !ast_write_span(stream, state->context, entry->node->span, true) ||
        fputs("\"];\n", stream) == EOF) return false;
    if (entry->parent != SIZE_MAX) {
        if (fprintf(stream, "  n%zu -> n%zu [label=\"%s", entry->parent, id, entry->role) < 0) return false;
        if (entry->index != SIZE_MAX && fprintf(stream, "[%zu]", entry->index) < 0) return false;
        if (fputs("\"];\n", stream) == EOF) return false;
    }
    return true;
}

bool ast_dot_print(FILE *stream, const AstContext *context, const AstNode *root)
{
    DotState state = {stream, context};
    return stream != NULL && context != NULL && root != NULL &&
        fputs("digraph MiniC_AST {\n  graph [ordering=out];\n  node [shape=box, fontname=\"Consolas\"];\n", stream) != EOF &&
        ast_walk(root, print_node, &state) && fputs("}\n", stream) != EOF && !ferror(stream);
}
