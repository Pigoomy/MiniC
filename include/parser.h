/**
 * MiniC 源文件解析接口
 *
 * 只执行词法/语法分析，成功不代表通过名字、类型或控制流语义检查。
 * 与 CLI 分离，便于测试和后续编译阶段复用。
 */
#ifndef MINIC_PARSER_H
#define MINIC_PARSER_H
#include "ast.h"
#include <stdio.h>

typedef enum MinicParseStatus {
    MINIC_PARSE_OK = 0,
    MINIC_PARSE_ERROR = 1,
    MINIC_PARSE_RESOURCE_ERROR = 2
} MinicParseStatus;

/* context 必须已经初始化；input 由调用者打开和关闭。
 * 每次调用登记一个文件名副本并清除旧 root。成功设置 root；失败保持 root 为空。
 * 同一上下文可连续解析，旧节点仍保留到上下文销毁，不复用旧文件编号。
 * source_name 为 NULL 时使用 <stdin>。语法诊断输出到 stderr。
 */
MinicParseStatus minic_parse_stream(AstContext *context, FILE *input,
                                    const char *source_name);
#endif
