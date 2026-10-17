/**
 * MiniC 静态语义公共诊断
 *
 * SS-* 编号直接对应语言规范第 11 章；资源失败与源程序语义错误分开报告。
 * 诊断和消息由分析上下文拥有，SourceSpan 仍引用输入 AST 的源文件表。
 */
#ifndef MINIC_SEMANTIC_H
#define MINIC_SEMANTIC_H
#include "ast.h"
#include <stdio.h>

typedef struct SemanticDiagnostic {
    SourceSpan span;
    const char *rule;
    const char *message;
    struct SemanticDiagnostic *next;
} SemanticDiagnostic;

typedef struct SemanticDiagnostics {
    SemanticDiagnostic *head;
    SemanticDiagnostic *tail;
    size_t count;
} SemanticDiagnostics;

bool semantic_diagnostics_print(FILE *stream, const AstContext *ast,
                                const SemanticDiagnostics *diagnostics);
#endif
