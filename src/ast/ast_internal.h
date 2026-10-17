/* AST 输出模块内部接口，不作为 parser 或后续语义分析的公共依赖。 */
#ifndef MINIC_AST_INTERNAL_H
#define MINIC_AST_INTERNAL_H
#include "ast.h"
#include <stdio.h>

typedef struct AstWalkEntry {
    const AstNode *node;
    size_t parent;       /* 根节点使用 SIZE_MAX。 */
    const char *role;
    size_t index;        /* 非列表子节点使用 SIZE_MAX。 */
    size_t depth;
} AstWalkEntry;
typedef bool (*AstWalkCallback)(const AstWalkEntry *, size_t id, void *user);

/* 显式工作栈先序遍历，不消耗与树深度成正比的 C 调用栈。 */
bool ast_walk(const AstNode *root, AstWalkCallback callback, void *user);
bool ast_write_escaped(FILE *stream, const char *text, bool dot);
bool ast_write_description(FILE *stream, const AstNode *node, bool dot);
bool ast_write_span(FILE *stream, const AstContext *context, SourceSpan span, bool dot);
#endif
