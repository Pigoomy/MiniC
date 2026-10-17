/**
 * MiniC AST Graphviz DOT 输出
 *
 * 节点编号按确定的先序遍历分配，不依赖内存地址；边标注语法角色和列表下标。
 * 只输出 DOT 文本，不启动外部 Graphviz，也不改变 AST。
 */
#ifndef MINIC_AST_DOT_H
#define MINIC_AST_DOT_H
#include "ast.h"
#include <stdio.h>

/* 参数和失败约定与 ast_print 一致；字符串按 DOT 引号规则转义。 */
bool ast_dot_print(FILE *stream, const AstContext *context, const AstNode *root);
#endif
