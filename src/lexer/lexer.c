/**
 * MiniC 词法分析器附加状态初始化
 *
 * 本文件只实现项目自有的 LexerState 初始化函数。
 * yylex_init_extra、yylex_destroy 和 yyset_in 等扫描器接口由 Flex 生成。
 */

#include "lexer.h"

#include <assert.h>

/* ============================================================================
 * 状态初始化
 * ============================================================================
 * 与 minic.l 的 lexer_advance 配合：初始化只设置起点，后续每次匹配
 * （包括空白和注释）都由 YY_USER_ACTION 推进 next 并填写 token 区间。
 */
void lexer_state_init(LexerState *state, AstContext *context, SourceFileId file)
{
    assert(state != NULL);
    assert(context != NULL);

    state->context = context;
    state->file = file;
    state->next.line = 1;
    state->next.column = 1;
}
