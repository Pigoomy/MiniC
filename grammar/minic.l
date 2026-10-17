/**
 * MiniC 词法分析器（Flex 源文件）
 *
 * 本文件是 Flex 词法分析器的源文件，经过 Flex 工具处理后生成 C 代码（lex.yy.c），
 * 再与 Bison 生成的语法分析器配合完成词法分析。
 *
 * Flex 文件采用三段式结构：
 *   1. 定义段（本文件开头到第一个 %%）：选项、C 代码和正则表达式宏
 *   2. 规则段（两个 %% 之间）：词法规则，每条规则包含"模式"和"动作"
 *   3. 用户代码段（第二个 %% 之后）：可选的辅助函数（本文件未使用）
 *
 * 词法分析器的职责：
 *   - 将源文件字符流切分为有意义的词法单元（token）
 *   - 识别关键字、标识符、字面量、运算符和分隔符
 *   - 跳过空白和注释
 *   - 记录每个 token 的源位置（行号、列号）
 *   - 报告词法错误（非法字符、格式错误的字面量等）
 */

/* ============================================================================
 * 第一部分：Flex 选项声明
 * ============================================================================
 * %option 指令配置 Flex 生成器的行为，影响生成代码的特性和接口。
 */

/* reentrant: 生成可重入（线程安全）的扫描器
 *   - 扫描器状态不存储在全局变量中，而是通过 yyextra 传递
 *   - 允许多个扫描器实例并发运行
 *
 * bison-bridge: 生成与 Bison 配合的接口
 *   - yylex() 接受 yylval 参数，用于传递 token 的语义值
 *   - 返回值是 token 类型（整数），语义值通过指针写入
 *
 * bison-locations: 启用位置跟踪
 *   - yylex() 接受 yylloc 参数，用于记录 token 的源位置
 *   - 每个 token 的开始和结束位置都会被记录
 */
%option reentrant bison-bridge bison-locations

/* noyywrap: 禁用 yywrap() 回调
 *   - 默认情况下，输入结束时 Flex 调用 yywrap() 决定是否继续
 *   - 设为 noyywrap 后，输入结束直接返回 0（EOF）
 *
 * nounput/noinput: 禁用 unput() 和 input() 函数
 *   - 这两个函数允许"回退"字符到输入流，但会禁用某些优化
 *   - 本扫描器不需要回退，禁用后可生成更高效的代码
 *
 * never-interactive: 声明扫描器不处理交互式输入
 *   - 允许 Flex 使用更激进的缓冲策略
 *   - 在严格 C11 模式下避免 fileno() 声明不可见的编译问题
 *
 * nodefault: 要求所有输入都必须被规则匹配
 *   - 如果有输入不匹配任何规则，Flex 会报错而不是默认回显
 *   - 帮助发现遗漏的词法规则
 *
 * extra-type="LexerState *": 定义 yyextra 的类型
 *   - yyextra 是用户自定义数据的载体，在可重入扫描器中替代全局状态
 *   - 本项目中指向 LexerState 结构，借用 AST 上下文并保存文件与位置
 */
%option noyywrap nounput noinput never-interactive
%option nodefault extra-type="LexerState *"

/* ============================================================================
 * 第二部分：C 代码定义段
 * ============================================================================
 * %{ ... %} 中的 C 代码会被原样复制到生成的 lex.yy.c 文件开头。
 * 这里放置头文件包含和辅助函数定义。
 */
%{
#include "lexer.h"
#include "minic.tab.h"

#include <stdint.h>
#include <stdio.h>

/**
 * lexer_advance: 更新扫描器的位置状态
 *
 * 每次匹配一个 token 后调用此函数，更新当前行号和列号，
 * 并将 token 的源位置记录到 location 中。
 *
 * @param state     扫描器状态（通过 yyextra 传递）
 * @param location  输出参数，记录 token 的开始和结束位置
 * @param text      匹配的文本
 * @param length    文本长度
 *
 * 位置跟踪规则：
 *   - 换行符 '\n' 使行号加 1，列号重置为 1
 *   - 其他字符使列号加 1
 *   - 位置使用半开区间 [begin, end)，便于错误报告
 */
static void lexer_advance(LexerState *state, SourceSpan *location,
                          const char *text, size_t length)
{
    size_t index;

    location->file = state->file;
    location->begin = state->next;
    for (index = 0; index < length; index++) {
        if (text[index] == '\n') {
            state->next.line++;
            state->next.column = 1;
        } else {
            state->next.column++;
        }
    }
    location->end = state->next;
}

/**
 * YY_USER_ACTION: Flex 宏钩子
 *
 * 每次匹配成功并执行动作之前，Flex 会自动展开此宏。
 * 这里利用它自动调用 lexer_advance()，确保每条规则都不需要手动更新位置。
 *
 * 关键变量：
 *   - yyextra: 用户自定义数据（LexerState *），通过 reentrant 选项启用
 *   - yylloc:  位置输出参数，通过 bison-locations 选项启用
 *   - yytext:  匹配的文本指针
 *   - yyleng:  匹配的文本长度
 */
#define YY_USER_ACTION                                                        \
    lexer_advance(yyextra, yylloc, yytext, (size_t)yyleng);

/**
 * lexical_error: 报告词法错误
 *
 * 输出格式为 "文件名:行号:列号: lexical error: 错误信息 near '文本'"，
 * 与 GCC 风格诊断一致，便于 IDE 和脚本解析。
 *
 * @param state     扫描器状态
 * @param location  错误发生位置
 * @param message   错误描述
 * @param text      触发错误的文本
 */
static void lexical_error(const LexerState *state, const SourceSpan *location,
                          const char *message, const char *text)
{
    const char *file_name = source_file_name(&state->context->source_files,
                                             state->file);

    fprintf(stderr, "%s:%u:%u: lexical error: %s near '%s'\n",
            file_name == NULL ? "<unknown>" : file_name,
            location->begin.line, location->begin.column, message, text);
}

/**
 * integer_lexeme: 解析整数字面量
 *
 * 将匹配到的文本转换为 AstIntegerLexeme 结构，包含：
 *   - text:     原始文本（用于错误报告和稳定输出）
 *   - base:     进制（十进制或十六进制）
 *   - magnitude: 数值大小（uint64_t）
 *   - magnitude_overflow: 是否溢出
 *
 * 溢出检测：
 *   使用 "magnitude > (UINT64_MAX - digit) / base" 判断下一次累加是否会溢出，
 *   避免直接计算 magnitude * base + digit 导致未定义行为。
 *   溢出后仍继续解析（消耗完整输入），但标记 overflow 供后续语义阶段处理。
 *
 * @param state   扫描器状态
 * @param text    匹配的文本
 * @param length  文本长度
 * @param base    进制（AST_INTEGER_DECIMAL 或 AST_INTEGER_HEXADECIMAL）
 * @return        解析结果
 */
static AstIntegerLexeme integer_lexeme(LexerState *state, const char *text,
                                       size_t length, AstIntegerBase base)
{
    AstIntegerLexeme result;
    size_t index = base == AST_INTEGER_HEXADECIMAL ? 2 : 0;

    /* 复制文本到 AST arena：yytext 是临时缓冲区，下次匹配会被覆盖 */
    result.text = ast_context_strdup(state->context, text);
    result.base = base;
    result.magnitude = 0;
    result.magnitude_overflow = false;
    for (; index < length; index++) {
        unsigned digit;
        const unsigned char character = (unsigned char)text[index];

        if (character >= '0' && character <= '9') {
            digit = character - '0';
        } else if (character >= 'a' && character <= 'f') {
            digit = character - 'a' + 10;
        } else {
            digit = character - 'A' + 10;
        }
        if (result.magnitude >
            (UINT64_MAX - digit) / (uint64_t)base) {
            result.magnitude_overflow = true;
        } else if (!result.magnitude_overflow) {
            result.magnitude = result.magnitude * (uint64_t)base + digit;
        }
    }
    return result;
}
%}

/* ============================================================================
 * 第三部分：正则表达式宏定义
 * ============================================================================
 * 在 %{ %} 之后、%% 之前，可以用 "名称  正则表达式" 的格式定义宏。
 * 在规则段中用 {名称} 引用，提高可读性和可维护性。
 *
 * 注意：这些宏只是文本替换，不是独立的词法规则。
 */

/* %x 定义排他性起始条件（exclusive start condition）。
 * COMMENT 用于处理跨行的块注释：匹配到斜杠星号后进入 COMMENT 状态，
 * 只有标记为 <COMMENT> 的规则才会生效，直到匹配到星号斜杠切回 INITIAL。
 */
%x COMMENT

/* DIGIT: 单个十进制数字 */
DIGIT           [0-9]

/* DECIMAL: 十进制整数字面量
 *   - 0 单独匹配（避免与 leading-zero 错误冲突）
 *   - 非零开头后跟任意数字
 *   注意：不允许前导零（如 007），这会被后面的错误规则捕获
 */
DECIMAL         (0|[1-9][0-9]*)

/* HEXDIGIT: 单个十六进制数字（大小写均可） */
HEXDIGIT        [0-9a-fA-F]

/* HEXADECIMAL: 十六进制整数字面量
 *   - 以 0x 或 0X 开头
 *   - 后跟至少一个十六进制数字
 */
HEXADECIMAL     0[xX]{HEXDIGIT}+

/* IDENTIFIER: 标识符
 *   - 以字母或下划线开头
 *   - 后跟字母、数字或下划线
 *   注意：关键字（如 int、if）也是合法的标识符模式，
 *   但因为关键字规则排在前面，Flex 的最长匹配+优先规则会先匹配关键字
 */
IDENTIFIER      [A-Za-z_][A-Za-z0-9_]*

/* ============================================================================
 * 第四部分：词法规则段
 * ============================================================================
 * 两个 %% 之间是规则段。每条规则包含：
 *   模式（正则表达式）  动作（C 代码）
 *
 * Flex 的匹配策略：
 *   1. 最长匹配优先：选择能匹配最多输入字符的规则
 *   2. 平局时先定义优先：多条规则匹配相同长度时，选择文件中靠前的
 *
 * 特殊变量（在动作中可用）：
 *   - yytext: 匹配的文本（char *）
 *   - yyleng: 匹配文本的长度（int）
 *   - yylval: 语义值指针（用于向 Bison 传递 token 的值）
 *   - yylloc: 位置指针（用于记录 token 的源位置）
 *   - yyextra: 用户自定义数据（LexerState *）
 *
 * 规则段注释规则：
 *   在规则段中，多行 C 注释必须用 %{ ... %} 包裹，否则 Flex 会把
 *   注释行误解析为规则模式。单行注释可以写在动作的花括号 { } 内。
 */
%%

%{
/* --- 关键字 ---
 * MiniC 的关键字集合，每个关键字返回对应的 token 类型常量。
 * 这些常量由 Bison 在 minic.tab.h 中定义。
 * 关键字必须排在标识符规则之前，因为两者模式相同长度，先定义的优先。
 */
%}
"void"          { return VOID; }
"int"           { return INT; }
"short"         { return SHORT; }
"char"          { return CHAR; }
"if"            { return IF; }
"else"          { return ELSE; }
"while"         { return WHILE; }
"break"         { return BREAK; }
"continue"      { return CONTINUE; }
"return"        { return RETURN; }

%{
/* --- 多字符运算符 ---
 * 多字符运算符必须在单字符运算符之前匹配。
 * Flex 的最长匹配原则确保 ">>" 不会被拆分为两个 ">"。
 * 特别注意 ">>>" 必须排在 ">>" 之前，因为两者都是合法 token。
 */
%}
"++"            { return INC; }
"--"            { return DEC; }
"=="            { return EQ; }
"!="            { return NE; }
"<="            { return LE; }
">="            { return GE; }
"&&"            { return LAND; }
"||"            { return LOR; }
"<<"            { return LSHIFT; }
">>>"           { return URSHIFT; }
">>"            { return RSHIFT; }

%{
/* --- 整数字面量 ---
 * 十六进制字面量：0x 或 0X 开头，后跟十六进制数字。
 * 调用 integer_lexeme() 解析文本并检测溢出。
 * yylval->integer 是 AstIntegerLexeme 结构，包含原始文本和数值。
 */
%}
{HEXADECIMAL}   {
                    yylval->integer = integer_lexeme(
                        yyextra, yytext, (size_t)yyleng,
                        AST_INTEGER_HEXADECIMAL);
                    return yyextra->context->failed ? INVALID_TOKEN :
                                                       INTEGER_LITERAL;
                }

%{
/* 格式错误的十六进制字面量：0x 后跟非法字符。 */
%}
0[xX][A-Za-z0-9_]* {
                    lexical_error(yyextra, yylloc,
                                  "malformed hexadecimal integer literal",
                                  yytext);
                    return INVALID_TOKEN;
                }

%{
/* 前导零/八进制字面量：MiniC 不支持八进制，禁止 0 后跟数字。 */
%}
0{DIGIT}+       {
                    lexical_error(yyextra, yylloc,
                                  "leading-zero/octal literals are not supported",
                                  yytext);
                    return INVALID_TOKEN;
                }

%{
/* 十进制字面量：0 或非零开头的数字序列。 */
%}
{DECIMAL}       {
                    yylval->integer = integer_lexeme(
                        yyextra, yytext, (size_t)yyleng,
                        AST_INTEGER_DECIMAL);
                    return yyextra->context->failed ? INVALID_TOKEN :
                                                       INTEGER_LITERAL;
                }

%{
/* --- 标识符 ---
 * 标识符以字母或下划线开头，后跟字母、数字或下划线。
 * 将文本复制到 AST arena 中，并通过 yylval->text 传递给 Bison。
 * 标识符的具体含义（变量名、函数名等）由后续名字解析阶段确定。
 */
%}
{IDENTIFIER}    {
                    /* 复制标识符文本到 AST arena，通过 yylval 传递给 Bison */
                    yylval->text = ast_context_strdup(yyextra->context, yytext);
                    return yylval->text == NULL ? INVALID_TOKEN : IDENTIFIER;
                }

%{
/* --- 注释处理 ---
 * MiniC 支持两种注释：
 *   - 行注释：// 到行尾
 *   - 块注释：斜杠星号 ... 星号斜杠（可跨行）
 *
 * 注释不产生 token，动作体为空（只消耗输入）。
 * 位置跟踪由 YY_USER_ACTION 自动完成。
 */
%}

%{
/* 行注释：// 后跟任意非换行字符，直接跳过 */
%}
"//"[^\r\n]*   { /* line comment */ }

%{
/* 块注释：使用 Flex 的"起始条件"（start condition）机制处理。
 *
 * %x COMMENT 在定义段中声明了排他性起始条件 COMMENT。
 * 当匹配到斜杠星号时，BEGIN(COMMENT) 切换到 COMMENT 状态。
 * 在 COMMENT 状态下，只有标记为 <COMMENT> 的规则才会生效。
 * 匹配到星号斜杠时，BEGIN(INITIAL) 切回初始状态。
 *
 * 这种机制允许块注释跨越多行，同时正确处理嵌套的换行符。
 */
%}
"/*"            { BEGIN(COMMENT); }
<COMMENT>"*/"   { BEGIN(INITIAL); }
<COMMENT>\n     { /* 块注释内的换行：位置由 YY_USER_ACTION 自动更新 */ }
<COMMENT>.      { /* 块注释内的其他字符：直接丢弃 */ }

%{
/* 块注释未闭合：到达文件末尾时仍在 COMMENT 状态。
 * 这是一个词法错误，报告后切回 INITIAL 状态并返回 INVALID_TOKEN。
 * <<EOF>> 是 Flex 的特殊模式，匹配文件结束。
 */
%}
<COMMENT><<EOF>> {
                    SourceSpan location = {
                        yyextra->file, yyextra->next, yyextra->next
                    };
                    lexical_error(yyextra, &location,
                                  "unterminated block comment", "<eof>");
                    *yylloc = location;
                    BEGIN(INITIAL);
                    return INVALID_TOKEN;
                }

%{
/* --- 空白和分隔符 --- */
%}

%{
/* 空白字符：空格、制表符、换行等，直接跳过。 */
%}
[ \t\v\f\r\n]+ { /* whitespace */ }

%{
/* 普通 EOF 也有零宽源位置，使空文件和末尾缺少分隔符的语法诊断准确。
 * EOF 不触发 YY_USER_ACTION，因此必须在这里显式填写。
 */
%}
<INITIAL><<EOF>> {
                    *yylloc = (SourceSpan){
                        yyextra->file, yyextra->next, yyextra->next
                    };
                    return 0;
                }

%{
/* 单字符分隔符和运算符：直接返回字符的 ASCII 值作为 token 类型。
 * 这种技巧简化了文法，因为 Bison 可以直接用字符字面量（如 ';'、'+'）
 * 作为 token，无需为每个单字符定义单独的 token 常量。
 *
 * 字符类中的特殊字符需要转义：
 *   - \[ \] 方括号在字符类中需要转义
 *   - \- 连字符放在末尾或转义，避免被解释为范围
 */
%}
[;,(){}\[\]+\-*/%<>=!~&^|$] { return yytext[0]; }

%{
/* --- 错误处理 ---
 * 最后的兜底规则：匹配任何未被上述规则处理的字符。
 * 由于设置了 nodefault 选项，必须有这条规则，否则 Flex 会报错。
 */
%}

%{
/* 非法字符：报告错误并返回 INVALID_TOKEN。 */
%}
.               {
                    lexical_error(yyextra, yylloc, "invalid character", yytext);
                    return INVALID_TOKEN;
                }

%%
