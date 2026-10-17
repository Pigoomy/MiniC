/**
 * MiniC 词法分析器公共接口
 *
 * 本文件定义通过 Flex 的 yyextra 传递的附加状态，并声明扫描器管理接口。
 * 具体词法规则、位置推进和词法诊断仍由 grammar/minic.l 实现。
 *
 * 依赖方向：
 *   - lexer.h 依赖 ast.h 提供源位置、文件编号和 AST 上下文；
 *   - Bison 生成的 minic.tab.h 可以包含 lexer.h；
 *   - lexer.h 不反向包含 minic.tab.h，避免循环依赖。
 */

#ifndef MINIC_LEXER_H
#define MINIC_LEXER_H

#include "ast.h"

#include <stdio.h>

/* ============================================================================
 * 第一部分：Flex 扫描器句柄
 * ============================================================================
 * yyscan_t 是 Flex 内部状态的不透明指针，不等同于 LexerState。
 * 使用与 Flex 相同的保护宏，使本文件在生成代码之前或之后包含都有效。
 */
#ifndef YY_TYPEDEF_YY_SCANNER_T
#define YY_TYPEDEF_YY_SCANNER_T
typedef void *yyscan_t;
#endif

/* ============================================================================
 * 第二部分：用户附加状态
 * ============================================================================
 * 每个扫描器实例使用独立的 LexerState，不通过全局变量共享扫描位置。
 * 输入缓冲区和 COMMENT 等起始条件属于 Flex 内部状态，不在这里重复保存。
 */
typedef struct LexerState {
    /* context：借用的上下文，负责文本存储、源文件表和分配失败状态。 */
    AstContext *context;

    /* file：当前输入文件的编号，与 token 的 SourceSpan.file 保持一致。 */
    SourceFileId file;

    /* next：下一个待扫描字符的位置，行号和列号均从 1 开始。
     * minic.l 按输入字节推进列号，制表符不展开为显示制表位。
     */
    SourcePosition next;
} LexerState;

/**
 * lexer_state_init: 初始化用户附加状态
 *
 * 只保存 context、file 并把 next 设置为第 1 行第 1 列，不申请任何内存。
 * 不创建 Flex 扫描器、不打开文件，也不重置已有扫描器的缓冲区或起始条件。
 *
 * @param state    待初始化的状态，不能为空
 * @param context  借用的 AST 上下文，不能为空，且须在扫描期间保持有效
 * @param file     源文件编号；是否为有效的非零编号由调用者检查
 *
 * state 须在关联的扫描器销毁前保持有效。它不拥有 context，因此不需要
 * 单独的销毁函数；Flex 扫描器应先于 AST 上下文销毁。
 */
void lexer_state_init(LexerState *state, AstContext *context, SourceFileId file);

/* ============================================================================
 * 第三部分：Flex 生成的管理接口
 * ============================================================================
 * 这些函数由 Flex 自动实现，不在 src/lexer/lexer.c 中重新定义。
 * yylex() 还依赖 Bison 的 YYSTYPE/YYLTYPE，继续在 minic.y 中声明。
 */

/* 创建扫描器并关联附加状态；成功返回 0，失败返回非 0。
 * state 通过指针关联，不复制其内容，也不接管其所有权。
 */
int yylex_init_extra(LexerState *state, yyscan_t *scanner);

/* 释放扫描器内部资源，不释放 LexerState、AstContext 或调用者的 FILE*。 */
int yylex_destroy(yyscan_t scanner);

/* 为新建的扫描器指定输入流；不负责打开或关闭文件。
 * 已开始扫描后切换输入还涉及 Flex 缓冲区管理，不能只重置 LexerState。
 */
void yyset_in(FILE *input, yyscan_t scanner);

#endif /* MINIC_LEXER_H */
