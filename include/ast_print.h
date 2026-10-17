/**
 * MiniC AST 稳定文本输出
 *
 * 按源码顺序输出节点种类、属性、子节点角色和源区间，不输出内存地址。
 * 不改变 AST，不实施语义检查；要求输入是构造接口生成的无环有效树。
 */
#ifndef MINIC_AST_PRINT_H
#define MINIC_AST_PRINT_H
#include "ast.h"
#include <stdio.h>

/* 成功返回 true；空参数、遍历存储不足或输出失败返回 false。
 * 输出流由调用者拥有；函数不关闭或刷新流，调用者仍须检查 fflush/fclose。
 */
bool ast_print(FILE *stream, const AstContext *context, const AstNode *root);
#endif
