/**
 * MiniC 词法接口与基础上下文测试
 *
 * 本测试使用真实 minic.l 生成的扫描器，以及真实 minic.y 生成的 token 头文件。
 * 不编译 parser 实现，因此无需尚未完成的 AST 构造、语义分析或后端模块。
 *
 * 验证层次：
 *   1. 公共头文件可以独立包含，重复包含不会重复定义类型；
 *   2. 文件名、arena 文本和扫描器状态具有正确的所有权与生命周期；
 *   3. 真实词法规则能传递 token、语义值和源位置，且扫描器实例互不干扰。
 */

#include "lexer.h"
#include "lexer.h"
#include "minic.tab.h"

#include <stdlib.h>
#include <string.h>

/* yylex 依赖生成头文件中的语义值类型，不放入公共 lexer.h。 */
int yylex(YYSTYPE *value, YYLTYPE *location, yyscan_t scanner);

/* ============================================================================
 * 第一部分：测试辅助设施
 * ============================================================================ */

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: check failed: %s\n",                       \
                    __func__, __LINE__, #condition);                          \
            return false;                                                      \
        }                                                                      \
    } while (0)

typedef struct LexerFixture {
    AstContext context;
    LexerState state;
    yyscan_t scanner;
    FILE *input;
} LexerFixture;

/* 与 minic.y 保持相同的清理顺序：扫描器、输入文件、上下文。 */
static void fixture_destroy(LexerFixture *fixture)
{
    if (fixture->scanner != NULL) {
        yylex_destroy(fixture->scanner);
    }
    if (fixture->input != NULL) {
        fclose(fixture->input);
    }
    ast_context_destroy(&fixture->context);
    fixture->scanner = NULL;
    fixture->input = NULL;
}

static bool fixture_init(LexerFixture *fixture, const char *text)
{
    const size_t length = strlen(text);
    SourceFileId file;

    *fixture = (LexerFixture){0};
    if (!ast_context_init(&fixture->context, 32)) {
        return false;
    }
    file = source_file_add(&fixture->context.source_files, "lexer-test.mc");
    if (file == 0) {
        goto failure;
    }
    lexer_state_init(&fixture->state, &fixture->context, file);
    fixture->input = tmpfile();
    if (fixture->input == NULL ||
        fwrite(text, 1, length, fixture->input) != length ||
        fseek(fixture->input, 0, SEEK_SET) != 0 ||
        yylex_init_extra(&fixture->state, &fixture->scanner) != 0) {
        goto failure;
    }
    yyset_in(fixture->input, fixture->scanner);
    return true;

failure:
    fixture_destroy(fixture);
    return false;
}

static bool span_equals(const SourceSpan *span, SourceFileId file,
                         unsigned begin_line, unsigned begin_column,
                         unsigned end_line, unsigned end_column)
{
    return span->file == file && span->begin.line == begin_line &&
        span->begin.column == begin_column && span->end.line == end_line &&
        span->end.column == end_column;
}

static bool expect_token(LexerFixture *fixture, int token,
                          unsigned begin_line, unsigned begin_column,
                          unsigned end_line, unsigned end_column)
{
    YYSTYPE value = {0};
    YYLTYPE location = {0};

    CHECK(yylex(&value, &location, fixture->scanner) == token);
    CHECK(span_equals(&location, fixture->state.file, begin_line, begin_column,
                      end_line, end_column));
    return true;
}

static bool expect_end(LexerFixture *fixture)
{
    YYSTYPE value = {0};
    YYLTYPE location = {0};

    /* 当前 minic.l 未为普通 EOF 指定位置，此处只检查返回值。 */
    CHECK(yylex(&value, &location, fixture->scanner) == 0);
    return true;
}

/* ============================================================================
 * 第二部分：基础类型、文件表与 arena
 * ============================================================================ */

static bool test_state_and_source_files(void)
{
    AstContext context;
    LexerState state;
    char name[] = "first.mc";
    const char *saved_name;
    SourceFileId file;
    unsigned index;

    CHECK(ast_context_init(&context, 0));
    CHECK(context.root == NULL && !context.failed);
    CHECK(source_file_name(&context.source_files, 0) == NULL);
    CHECK(source_file_name(&context.source_files, 1) == NULL);
    CHECK(source_file_add(&context.source_files, NULL) == 0);
    file = source_file_add(&context.source_files, name);
    CHECK(file == 1);
    saved_name = source_file_name(&context.source_files, file);
    CHECK(saved_name != NULL && saved_name != name);
    name[0] = 'X';
    CHECK(strcmp(saved_name, "first.mc") == 0);

    /* 反复触发指针数组扩容，已有文件名及其地址必须仍然有效。 */
    for (index = 0; index < 128; index++) {
        char generated_name[32];
        snprintf(generated_name, sizeof(generated_name), "file_%u.mc", index);
        CHECK(source_file_add(&context.source_files, generated_name) == index + 2);
    }
    CHECK(source_file_name(&context.source_files, file) == saved_name);
    CHECK(strcmp(saved_name, "first.mc") == 0);
    CHECK(source_file_add(&context.source_files, "first.mc") == 130);
    CHECK(source_file_name(&context.source_files, 131) == NULL);
    lexer_state_init(&state, &context, file);
    CHECK(state.context == &context && state.file == file);
    CHECK(state.next.line == 1 && state.next.column == 1);

    /* 驱动先初始化状态再检查编号，初始化函数本身不拒绝编号 0。 */
    lexer_state_init(&state, &context, 0);
    CHECK(state.file == 0 && !context.failed);
    ast_context_destroy(&context);
    CHECK(context.source_files.names == NULL && context.source_files.count == 0);
    ast_context_destroy(&context);
    CHECK(source_file_add(NULL, "unused.mc") == 0);
    CHECK(source_file_name(NULL, 1) == NULL);
    return true;
}

static bool test_context_storage(void)
{
    AstContext context;
    char text[] = "persistent";
    const char *saved_text;
    const char *empty_text;
    unsigned index;

    CHECK(ast_context_init(&context, 64));
    saved_text = ast_context_strdup(&context, text);
    CHECK(saved_text != NULL && saved_text != text);
    text[0] = 'X';
    CHECK(strcmp(saved_text, "persistent") == 0);
    empty_text = ast_context_strdup(&context, "");
    CHECK(empty_text != NULL && strcmp(empty_text, "") == 0);

    /* 大量跨块分配不能移动已有文本，且每次返回地址都要满足最大对齐。 */
    for (index = 0; index < 200; index++) {
        const size_t size = index % 31 + 1;
        void *memory = ast_context_alloc(&context, size);
        CHECK(memory != NULL);
        CHECK((uintptr_t)memory % _Alignof(max_align_t) == 0);
        memset(memory, 0x5a, size);
    }
    CHECK(ast_context_alloc(&context, 0) != NULL);
    CHECK(ast_context_alloc(&context, 10000) != NULL);
    CHECK(strcmp(saved_text, "persistent") == 0 && !context.failed);

    /* SIZE_MAX 请求必须在分配前拒绝，错误标记保持到上下文销毁或重建。 */
    CHECK(ast_context_alloc(&context, SIZE_MAX) == NULL && context.failed);
    CHECK(ast_context_strdup(&context, "after failure") == NULL);
    CHECK(strcmp(saved_text, "persistent") == 0);
    ast_context_destroy(&context);
    CHECK(!context.failed && context.arena_blocks == NULL);

    CHECK(ast_context_init(&context, SIZE_MAX));
    CHECK(ast_context_alloc(&context, 1) == NULL && context.failed);
    ast_context_destroy(&context);
    CHECK(ast_context_init(&context, 0));
    CHECK(ast_context_strdup(&context, NULL) == NULL && context.failed);
    ast_context_destroy(&context);
    CHECK(!ast_context_init(NULL, 0));
    CHECK(ast_context_alloc(NULL, 1) == NULL);
    CHECK(ast_context_strdup(NULL, "unused") == NULL);
    ast_context_destroy(NULL);
    return true;
}

/* ============================================================================
 * 第三部分：真实扫描器的 token、语义值和位置
 * ============================================================================ */

static bool test_keywords_and_operators(void)
{
    static const int keywords[] = {
        VOID, INT, SHORT, CHAR, IF, ELSE, WHILE, BREAK, CONTINUE, RETURN,
        IDENTIFIER, IDENTIFIER, IDENTIFIER, IDENTIFIER
    };
    static const int operators[] = {
        URSHIFT, RSHIFT, '>', LSHIFT, '<', INC, DEC, EQ, NE, LE, GE, LAND, LOR,
        '+', '-', '*', '/', '%', '=', '!', '~', '&', '^', '|', '$',
        ';', ',', '(', ')', '{', '}', '[', ']'
    };
    LexerFixture fixture;
    YYSTYPE value = {0};
    YYLTYPE location = {0};
    size_t index;

    CHECK(fixture_init(&fixture,
        "void int short char if else while break continue return "
        "main interruptServer0 KEY_STATUS intx"));
    for (index = 0; index < sizeof(keywords) / sizeof(keywords[0]); index++) {
        CHECK(yylex(&value, &location, fixture.scanner) == keywords[index]);
    }
    CHECK(strcmp(value.text, "intx") == 0);
    CHECK(expect_end(&fixture));
    fixture_destroy(&fixture);

    CHECK(fixture_init(&fixture,
        ">>> >> > << < ++ -- == != <= >= && || + - * / % = ! ~ & ^ | $ "
        "; , ( ) { } [ ]"));
    for (index = 0; index < sizeof(operators) / sizeof(operators[0]); index++) {
        CHECK(yylex(&value, &location, fixture.scanner) == operators[index]);
    }
    CHECK(expect_end(&fixture));
    fixture_destroy(&fixture);
    return true;
}

static bool test_locations_and_text_lifetime(void)
{
    LexerFixture fixture;
    YYSTYPE value = {0};
    YYLTYPE location = {0};
    const char *saved_name;

    CHECK(fixture_init(&fixture,
        "int \tname;\r\n// line\r\n/* block\ncomment */short x;"));
    CHECK(expect_token(&fixture, INT, 1, 1, 1, 4));
    CHECK(yylex(&value, &location, fixture.scanner) == IDENTIFIER);
    CHECK(span_equals(&location, fixture.state.file, 1, 6, 1, 10));
    saved_name = value.text;
    CHECK(strcmp(saved_name, "name") == 0);
    CHECK(expect_token(&fixture, ';', 1, 10, 1, 11));
    CHECK(expect_token(&fixture, SHORT, 4, 11, 4, 16));
    CHECK(expect_token(&fixture, IDENTIFIER, 4, 17, 4, 18));
    CHECK(expect_token(&fixture, ';', 4, 18, 4, 19));
    CHECK(expect_end(&fixture));
    CHECK(fixture.state.next.line == 4 && fixture.state.next.column == 19);
    CHECK(strcmp(saved_name, "name") == 0);

    /* 销毁 Flex 扫描器不应使上下文拥有的 token 文本失效。 */
    yylex_destroy(fixture.scanner);
    fixture.scanner = NULL;
    CHECK(strcmp(saved_name, "name") == 0);
    fixture_destroy(&fixture);
    return true;
}

static bool test_integer_lexemes(void)
{
    static const struct IntegerCase {
        const char *text;
        AstIntegerBase base;
        uint64_t magnitude;
        bool overflow;
    } cases[] = {
        {"0", AST_INTEGER_DECIMAL, 0, false},
        {"42", AST_INTEGER_DECIMAL, 42, false},
        {"0Xff", AST_INTEGER_HEXADECIMAL, 255, false},
        {"0xffffffff", AST_INTEGER_HEXADECIMAL, UINT32_MAX, false},
        {"2147483648", AST_INTEGER_DECIMAL, UINT64_C(2147483648), false},
        {"18446744073709551615", AST_INTEGER_DECIMAL, UINT64_MAX, false},
        {"0xffffffffffffffff", AST_INTEGER_HEXADECIMAL, UINT64_MAX, false},
        {"18446744073709551616", AST_INTEGER_DECIMAL, 0, true},
        {"0x10000000000000000", AST_INTEGER_HEXADECIMAL, 0, true}
    };
    LexerFixture fixture;
    YYSTYPE value = {0};
    YYLTYPE location = {0};
    const char *saved_text[sizeof(cases) / sizeof(cases[0])];
    size_t index;

    CHECK(fixture_init(&fixture,
        "0 42 0Xff 0xffffffff 2147483648 18446744073709551615 "
        "0xffffffffffffffff 18446744073709551616 0x10000000000000000"));
    for (index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        CHECK(yylex(&value, &location, fixture.scanner) == INTEGER_LITERAL);
        CHECK(value.integer.base == cases[index].base);
        CHECK(value.integer.magnitude_overflow == cases[index].overflow);
        if (!cases[index].overflow) {
            CHECK(value.integer.magnitude == cases[index].magnitude);
        }
        saved_text[index] = value.integer.text;
        CHECK(strcmp(saved_text[index], cases[index].text) == 0);
    }
    CHECK(expect_end(&fixture));
    CHECK(!fixture.context.failed);
    for (index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        CHECK(strcmp(saved_text[index], cases[index].text) == 0);
    }
    fixture_destroy(&fixture);
    return true;
}

static bool test_invalid_tokens(void)
{
    static const char *const inputs[] = {
        "012", "0x", "0xG1", "0x1g", "@", "\"", "'", "/* open"
    };
    size_t index;

    /* 本组故意触发 lexical error 诊断，INVALID_TOKEN 才是期望结果。 */
    for (index = 0; index < sizeof(inputs) / sizeof(inputs[0]); index++) {
        LexerFixture fixture;
        YYSTYPE value = {0};
        YYLTYPE location = {0};

        CHECK(fixture_init(&fixture, inputs[index]));
        CHECK(yylex(&value, &location, fixture.scanner) == INVALID_TOKEN);
        CHECK(expect_end(&fixture));
        fixture_destroy(&fixture);
    }
    return true;
}

static bool test_empty_and_comment_only_input(void)
{
    LexerFixture fixture;

    CHECK(fixture_init(&fixture, ""));
    CHECK(expect_end(&fixture));
    CHECK(fixture.state.next.line == 1 && fixture.state.next.column == 1);
    fixture_destroy(&fixture);
    CHECK(fixture_init(&fixture, "\r\n/* closed */ // end"));
    CHECK(expect_end(&fixture));
    CHECK(fixture.state.next.line == 2 && fixture.state.next.column == 20);
    fixture_destroy(&fixture);
    return true;
}

static bool test_independent_scanners(void)
{
    LexerFixture first;
    LexerFixture second;

    CHECK(fixture_init(&first, "int x"));
    CHECK(fixture_init(&second, "short\nother"));
    CHECK(first.state.context != second.state.context);
    CHECK(expect_token(&first, INT, 1, 1, 1, 4));
    CHECK(expect_token(&second, SHORT, 1, 1, 1, 6));
    CHECK(expect_token(&first, IDENTIFIER, 1, 5, 1, 6));
    CHECK(expect_token(&second, IDENTIFIER, 2, 1, 2, 6));
    CHECK(expect_end(&first));
    CHECK(expect_end(&second));
    fixture_destroy(&first);
    fixture_destroy(&second);
    return true;
}

static bool test_context_failure_propagation(void)
{
    LexerFixture fixture;
    YYSTYPE value = {0};
    YYLTYPE location = {0};

    CHECK(fixture_init(&fixture, "name 123"));
    CHECK(ast_context_alloc(&fixture.context, SIZE_MAX) == NULL);
    CHECK(yylex(&value, &location, fixture.scanner) == INVALID_TOKEN);
    CHECK(value.text == NULL);
    CHECK(yylex(&value, &location, fixture.scanner) == INVALID_TOKEN);
    CHECK(value.integer.text == NULL && fixture.context.failed);
    CHECK(expect_end(&fixture));
    fixture_destroy(&fixture);
    return true;
}

/* ============================================================================
 * 第四部分：测试入口
 * ============================================================================ */

int main(void)
{
    static const struct TestCase {
        const char *name;
        bool (*run)(void);
    } tests[] = {
        {"state and source files", test_state_and_source_files},
        {"context storage", test_context_storage},
        {"keywords and operators", test_keywords_and_operators},
        {"locations and text lifetime", test_locations_and_text_lifetime},
        {"integer lexemes", test_integer_lexemes},
        {"invalid tokens (diagnostics expected)", test_invalid_tokens},
        {"empty and comment-only input", test_empty_and_comment_only_input},
        {"independent scanners", test_independent_scanners},
        {"context failure propagation", test_context_failure_propagation}
    };
    size_t index;

    for (index = 0; index < sizeof(tests) / sizeof(tests[0]); index++) {
        if (!tests[index].run()) {
            fprintf(stderr, "FAIL: %s\n", tests[index].name);
            return EXIT_FAILURE;
        }
        printf("PASS: %s\n", tests[index].name);
    }
    printf("All %zu lexer tests passed.\n", sizeof(tests) / sizeof(tests[0]));
    return EXIT_SUCCESS;
}
