/**
 * MiniC 词法/语法分析生命周期封装
 *
 * 每次解析使用新的 Flex 扫描器，避免 COMMENT 状态或缓冲区跨文件泄漏。
 * AST 不依赖扫描器存活，解析结束可先销毁扫描器，再交给打印或后续分析阶段。
 */
#include "parser.h"
#include "lexer.h"
#include "minic.tab.h"

MinicParseStatus minic_parse_stream(AstContext *context, FILE *input,
                                    const char *source_name)
{
    LexerState state;
    yyscan_t scanner = NULL;
    SourceFileId file;
    int status;

    if (context == NULL) return MINIC_PARSE_ERROR;
    context->root = NULL;
    if (context->failed) return MINIC_PARSE_RESOURCE_ERROR;
    if (input == NULL) return MINIC_PARSE_ERROR;
    file = source_file_add(&context->source_files,
                           source_name == NULL ? "<stdin>" : source_name);
    if (file == 0) {
        context->failed = true;
        return MINIC_PARSE_RESOURCE_ERROR;
    }
    lexer_state_init(&state, context, file);
    if (yylex_init_extra(&state, &scanner) != 0) {
        context->failed = true;
        return MINIC_PARSE_RESOURCE_ERROR;
    }
    yyset_in(input, scanner);
    status = yyparse(context, scanner);
    yylex_destroy(scanner);
    if (status == 2) context->failed = true;
    if (status != 0 || context->failed || context->root == NULL) {
        context->root = NULL;
        return context->failed ? MINIC_PARSE_RESOURCE_ERROR : MINIC_PARSE_ERROR;
    }
    return MINIC_PARSE_OK;
}
