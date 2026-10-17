/* 静态语义内部公共设施；不属于 AST 输出模块，也不暴露生成器内部类型。 */
#ifndef MINIC_SEMANTIC_INTERNAL_H
#define MINIC_SEMANTIC_INTERNAL_H
#include "type_check.h"
#include <stdarg.h>

typedef struct SemanticRecord {
    NameBinding binding;
    size_t parent;
    size_t function;
    size_t loop;
} SemanticRecord;

struct SemanticIndex {
    SemanticRecord *records;
    size_t count;
    size_t capacity;
    size_t *slots;
    size_t slot_count;
};

enum { STATIC_PASS_A = 1, STATIC_PASS_B = 2, STATIC_PASS_C = 4, STATIC_PASS_MMIO = 8 };

bool semantic_index_build(SemanticIndex *index, const AstNode *root);
void semantic_index_destroy(SemanticIndex *index);
size_t semantic_index_find(const SemanticIndex *index, const AstNode *node);
bool semantic_report(AstContext *storage, SemanticDiagnostics *diagnostics,
                      SourceSpan span, const char *rule, const char *format, ...);
void static_report(StaticAnalysisContext *context, const AstNode *node,
                    const char *rule, const char *format, ...);
bool semantic_report_v(AstContext *storage, SemanticDiagnostics *diagnostics,
                        SourceSpan span, const char *rule, const char *format, va_list args);
bool semantic_is_integer(AstTypeSpec type);
unsigned semantic_type_width(AstTypeSpec type);
bool semantic_is_interrupt(const char *name);
const AstNodeList *semantic_parameters(const AstNode *node);
AstTypeSpec semantic_function_type(const AstNode *node);
const char *semantic_function_name(const AstNode *node);
StaticNodeInfo *semantic_info(StaticAnalysisContext *context, const AstNode *node);
bool semantic_is_statement(AstNodeKind kind);
#endif
