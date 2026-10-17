/**
 * AST 文本打印与共享标签格式化
 *
 * 文本输出和 DOT 共用属性格式，避免两份遍历遗漏不同节点。
 * 输出函数只读取 AST；格式化临时缓冲区不进入上下文，不改变 arena 或 root。
 */
#include "ast_print.h"
#include "ast_internal.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>

/* DOT 引号字符串与普通文本都将控制字符显式转义，避免文件名破坏输出结构。 */
bool ast_write_escaped(FILE *stream, const char *text, bool dot)
{
    const unsigned char *cursor = (const unsigned char *)text;
    if (text == NULL) return false;
    while (*cursor != '\0') {
        int character = *cursor++;
        switch (character) {
        case '\\': if (fputs("\\\\", stream) == EOF) return false; break;
        case '"': if (fputs(dot ? "\\\"" : "\"", stream) == EOF) return false; break;
        case '\n': if (fputs("\\n", stream) == EOF) return false; break;
        case '\r': if (fputs("\\r", stream) == EOF) return false; break;
        case '\t': if (fputs("\\t", stream) == EOF) return false; break;
        default:
            if (character < 32 || character == 127) {
                /* DOT 不定义 C 式 \x 转义；双反斜杠使其显示为普通文本。 */
                if (fprintf(stream, dot ? "\\\\x%02x" : "\\x%02x", (unsigned)character) < 0) return false;
            } else if (fputc(character, stream) == EOF) return false;
        }
    }
    return !ferror(stream);
}

/* 短标签用栈缓冲区，长名称/长字面量按实际长度分配，不静默截断。 */
static bool write_format(FILE *stream, bool dot, const char *format, ...)
{
    char local[192];
    char *buffer = local;
    int length;
    bool result;
    va_list args;
    va_list copy;
    va_start(args, format);
    va_copy(copy, args);
    length = vsnprintf(local, sizeof(local), format, args);
    va_end(args);
    if (length < 0) { va_end(copy); return false; }
    if ((size_t)length >= sizeof(local)) {
        buffer = malloc((size_t)length + 1);
        if (buffer == NULL) { va_end(copy); return false; }
        if (vsnprintf(buffer, (size_t)length + 1, format, copy) != length) {
            free(buffer); va_end(copy); return false;
        }
    }
    va_end(copy);
    result = ast_write_escaped(stream, buffer, dot);
    if (buffer != local) free(buffer);
    return result;
}

bool ast_write_description(FILE *stream, const AstNode *node, bool dot)
{
    const char *kind = ast_node_kind_name(node->kind);
    if (kind == NULL || !ast_write_escaped(stream, kind, dot)) return false;
    switch (node->kind) {
    case AST_VAR_DECL: {
        const AstVarDecl *n = (const AstVarDecl *)node;
        return write_format(stream, dot, " name=\"%s\" type=%s", n->name, ast_type_spec_name(n->type));
    }
    case AST_ARRAY_DECL: {
        const AstArrayDecl *n = (const AstArrayDecl *)node;
        return write_format(stream, dot, " name=\"%s\" type=%s", n->name, ast_type_spec_name(n->type));
    }
    case AST_PARAM_DECL: {
        const AstParamDecl *n = (const AstParamDecl *)node;
        return write_format(stream, dot, " name=\"%s\" type=%s kind=%s", n->name,
                            ast_type_spec_name(n->type), n->parameter_kind == AST_PARAM_ARRAY ? "array" : "scalar");
    }
    case AST_FUNCTION_DECL: {
        const AstFunctionDecl *n = (const AstFunctionDecl *)node;
        return write_format(stream, dot, " name=\"%s\" returns=%s", n->name, ast_type_spec_name(n->return_type));
    }
    case AST_FUNCTION_DEF: {
        const AstFunctionDef *n = (const AstFunctionDef *)node;
        return write_format(stream, dot, " name=\"%s\" returns=%s", n->name, ast_type_spec_name(n->return_type));
    }
    case AST_INTEGER_EXPR: {
        const AstIntegerExpr *n = (const AstIntegerExpr *)node;
        if (!write_format(stream, dot, " text=\"%s\" base=%u overflow=%s", n->lexeme.text,
                          (unsigned)n->lexeme.base, n->lexeme.magnitude_overflow ? "true" : "false")) return false;
        return n->lexeme.magnitude_overflow || write_format(stream, dot, " magnitude=%" PRIu64, n->lexeme.magnitude);
    }
    case AST_NAME_EXPR: return write_format(stream, dot, " name=\"%s\"", ((const AstNameExpr *)node)->name);
    case AST_UNARY_EXPR: return write_format(stream, dot, " op=%s", ast_unary_op_name(((const AstUnaryExpr *)node)->operation));
    case AST_BINARY_EXPR: return write_format(stream, dot, " op=%s", ast_binary_op_name(((const AstBinaryExpr *)node)->operation));
    case AST_ARRAY_SUBSCRIPT_EXPR: return write_format(stream, dot, " name=\"%s\"", ((const AstArraySubscriptExpr *)node)->name);
    case AST_CALL_EXPR: return write_format(stream, dot, " name=\"%s\"", ((const AstCallExpr *)node)->name);
    case AST_MMIO_ADDRESS: {
        const AstMmioAddress *n = (const AstMmioAddress *)node;
        if (n->address_kind == AST_MMIO_NAME_ADDRESS) return write_format(stream, dot, " kind=name name=\"%s\"", n->value.name);
        return n->address_kind == AST_MMIO_INTEGER_ADDRESS && ast_write_escaped(stream, " kind=integer", dot);
    }
    default: return true;
    }
}

bool ast_write_span(FILE *stream, const AstContext *context, SourceSpan span, bool dot)
{
    const char *name = source_file_name(&context->source_files, span.file);
    return write_format(stream, dot, " @%s:%u:%u-%u:%u", name == NULL ? "<unknown>" : name,
                        span.begin.line, span.begin.column, span.end.line, span.end.column);
}

typedef struct PrintState { FILE *stream; const AstContext *context; } PrintState;

static bool print_node(const AstWalkEntry *entry, size_t id, void *user)
{
    PrintState *state = user;
    size_t index;
    (void)id;
    /* 极深树压缩显示缩进但不丢节点；遍历本身不限制树深度。 */
    for (index = 0; index < entry->depth && index < 64; index++) {
        if (fputs("  ", state->stream) == EOF) return false;
    }
    if (entry->depth > 64 && fprintf(state->stream, "[depth=%zu] ", entry->depth) < 0) return false;
    if (fputs(entry->role, state->stream) == EOF) return false;
    if (entry->index != SIZE_MAX && fprintf(state->stream, "[%zu]", entry->index) < 0) return false;
    return fputs(": ", state->stream) != EOF &&
        ast_write_description(state->stream, entry->node, false) &&
        ast_write_span(state->stream, state->context, entry->node->span, false) &&
        fputc('\n', state->stream) != EOF;
}

bool ast_print(FILE *stream, const AstContext *context, const AstNode *root)
{
    PrintState state = {stream, context};
    return stream != NULL && context != NULL && root != NULL &&
        ast_walk(root, print_node, &state) && !ferror(stream);
}
