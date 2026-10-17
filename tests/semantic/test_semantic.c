/**
 * MiniC 静态语义回归测试
 *
 * 先通过真实 Flex/Bison 前端形成 AST，再检查接受集合、规则编号和旁表事实。
 * 负例必须被语义阶段拒绝，不能用语法错误或资源失败冒充检查成功。
 */
#include "parser.h"
#include "ast_print.h"
#include "type_check.h"
#include "flow_check.h"
#include "symbol_print.h"
#include "type_print.h"
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __func__, __LINE__, #condition); return false; \
} } while (0)

typedef struct Fixture {
    AstContext ast;
    PortCatalog ports;
    NameResolutionContext names;
    StaticAnalysisContext analysis;
} Fixture;

static FILE *text_stream(const char *text)
{
    FILE *stream = tmpfile();
    size_t length = strlen(text);
    if (stream == NULL) return NULL;
    if (fwrite(text, 1, length, stream) != length || fseek(stream, 0, SEEK_SET) != 0) {
        fclose(stream); return NULL;
    }
    return stream;
}

static char *read_stream(FILE *stream)
{
    long length;
    char *text;
    if (fflush(stream) != 0 || fseek(stream, 0, SEEK_END) != 0 || (length = ftell(stream)) < 0) return NULL;
    text = malloc((size_t)length + 1);
    if (text == NULL) return NULL;
    rewind(stream);
    if (fread(text, 1, (size_t)length, stream) != (size_t)length) { free(text); return NULL; }
    text[length] = '\0';
    return text;
}

static bool fixture_parse(Fixture *fixture, const char *source, bool ports)
{
    FILE *input;
    MinicParseStatus status;
    memset(fixture, 0, sizeof(*fixture));
    if (!ast_context_init(&fixture->ast, 0) || !port_catalog_init_minisys_rv(&fixture->ports) ||
        !name_resolution_context_init(&fixture->names, 0)) return false;
    /* 仅用于测试，不是尚未冻结的 Minisys-RV 端口映射。 */
    if (ports && (!port_catalog_add(&fixture->ports, "TEST_RO", 0x2000, 16, true, false) ||
        !port_catalog_add(&fixture->ports, "TEST_WO", 0x2002, 16, false, true) ||
        !port_catalog_add(&fixture->ports, "TEST_RW", 0x2004, 16, true, true) ||
        !port_catalog_add(&fixture->ports, "TEST_BYTE", 0x2006, 8, true, true) ||
        !port_catalog_add(&fixture->ports, "TEST_ODD", 0x2009, 16, true, true))) return false;
    input = text_stream(source);
    if (input == NULL) return false;
    status = minic_parse_stream(&fixture->ast, input, "semantic.mc");
    fclose(input);
    return status == MINIC_PARSE_OK;
}

static bool fixture_analyze(Fixture *fixture)
{
    (void)name_resolution_run(&fixture->names, &fixture->ast, &fixture->ports);
    if (fixture->names.failed || !static_analysis_context_init(&fixture->analysis,
        &fixture->ast, &fixture->names, &fixture->ports, PROFILE_BASIC, 0)) return false;
    return static_analysis_run(&fixture->analysis);
}

static void fixture_destroy(Fixture *fixture)
{
    static_analysis_context_destroy(&fixture->analysis);
    name_resolution_context_destroy(&fixture->names);
    port_catalog_destroy(&fixture->ports);
    ast_context_destroy(&fixture->ast);
}

static bool has_rule(const Fixture *fixture, const char *rule)
{
    const SemanticDiagnostic *item;
    for (item = fixture->names.diagnostics.head; item != NULL; item = item->next)
        if (strcmp(item->rule, rule) == 0) return true;
    for (item = fixture->analysis.diagnostics.head; item != NULL; item = item->next)
        if (strcmp(item->rule, rule) == 0) return true;
    return false;
}

static size_t source_case_count;

static bool check_source(const char *source, const char *rule)
{
    Fixture fixture;
    bool accepted;
    bool correct;
    CHECK(fixture_parse(&fixture, source, true));
    accepted = fixture_analyze(&fixture);
    correct = !fixture.names.failed && !fixture.analysis.failed &&
        (rule == NULL ? accepted : !accepted && has_rule(&fixture, rule));
    if (!correct) {
        fprintf(stderr, "unexpected result (expected %s): %s\n", rule == NULL ? "accept" : rule, source);
        name_diagnostics_print(stderr, &fixture.ast, &fixture.names);
        static_diagnostics_print(stderr, &fixture.ast, &fixture.analysis);
    }
    fixture_destroy(&fixture);
    source_case_count++;
    return correct;
}

#define GOOD(source) CHECK(check_source(source, NULL))
#define BAD(source, rule) CHECK(check_source(source, rule))

/* ---------- 名称、双命名空间与函数原型合并 ---------- */
static bool test_names(void)
{
    GOOD("int f; int f(void){return 1;} void main(void){int f; f=f();}");
    GOOD("int x; int f(int x){return x;} void main(void){int x; x=f(1);}");
    GOOD("int f(int a[2]); int f(int b[99]); int f(int c[1]){return c[0];} void main(void){int a[3]; f((a));}");
    GOOD("int f(int x){if(x)return f(x-1); return 0;} void main(void){f(3);}");
    GOOD("int g(int x); int f(int x){if(x)return g(x-1);return 0;} int g(int x){return f(x);} void main(void){f(2);}");
    GOOD("void f(int a); void f(int b); void f(int c){} void main(void){f(0);}");
    BAD("void main(void){x=1;} int x;", "SS-NAME-01");
    BAD("void main(void){f();} void f(void){}", "SS-NAME-01");
    BAD("int f; void main(void){f();}", "SS-NAME-01");
    BAD("void f(void){} void main(void){f;}", "SS-NAME-01");
    BAD("int x; int x; void main(void){}", "SS-NAME-02");
    BAD("void main(void){int x; short x;}", "SS-NAME-02");
    BAD("int f(int a){char a;return 1;} void main(void){}", "SS-NAME-02");
    BAD("void f(int a, short a); void main(void){}", "SS-NAME-02");
    BAD("int f(int a); short f(int a); void main(void){}", "SS-NAME-03");
    BAD("int f(int a); int f(short a); void main(void){}", "SS-NAME-03");
    BAD("int f(int a); int f(int a[1]); void main(void){}", "SS-NAME-03");
    BAD("int f(void); int f(int a); void main(void){}", "SS-NAME-03");
    BAD("void f(void){} void f(void){} void main(void){}", "SS-NAME-03");
    BAD("int TEST_RO; void main(void){}", "SS-NAME-04");
    BAD("void TEST_RO(void); void main(void){}", "SS-NAME-04");
    BAD("void TEST_RO(void){} void main(void){}", "SS-NAME-04");
    BAD("void main(void){int TEST_RO;}", "SS-NAME-04");
    BAD("void f(int TEST_RO){} void main(void){}", "SS-NAME-04");
    return true;
}

/* ---------- 字面量、数组长度与宿主整数安全 ---------- */
static bool test_declarations(void)
{
    GOOD("int a[2147483647]; void main(void){2147483647; -2147483648; (-2147483648); 0x80000000;0xffffffff;}");
    GOOD("int a[0x7fffffff]; void f(short a[1]){} void main(void){short a[2];f(a);}");
    BAD("void main(void){2147483648;}", "SS-DECL-03");
    BAD("void main(void){-(2147483648);}", "SS-DECL-03");
    BAD("void main(void){+2147483648;}", "SS-DECL-03");
    BAD("void main(void){-2147483649;}", "SS-DECL-03");
    BAD("void main(void){0x100000000;}", "SS-DECL-03");
    BAD("void main(void){18446744073709551616;}", "SS-DECL-03");
    BAD("void main(void){0x10000000000000000;}", "SS-DECL-03");
    BAD("int a[0]; void main(void){}", "SS-DECL-02");
    BAD("int a[2147483648]; void main(void){}", "SS-DECL-02");
    BAD("int a[0x80000000]; void main(void){}", "SS-DECL-02");
    BAD("int a[0xffffffff]; void main(void){}", "SS-DECL-02");
    BAD("void f(int a[0]); void main(void){}", "SS-DECL-02");
    BAD("void f(int a[2147483648]); void main(void){}", "SS-DECL-02");
    return true;
}

/* ---------- 值类别、提升、窄化及调用边界 ---------- */
static bool test_types(void)
{
    GOOD("short f(char a, short b, int c){return a+b+c;} void main(void){short s;char c;int x;s=f(x,c,s);++s;--c;}");
    GOOD("void f(void){} void main(void){f();(f());}");
    GOOD("void main(void){int a[2];char c[2];a[0]=1;++a[1];--c[0];}");
    GOOD("void f(int a[2]){} void g(int a[3]){f((a));} void main(void){int a[1];g(a);}");
    /* 基础语言不因未初始化读取拒绝程序，也不猜测运行时下标范围。 */
    GOOD("void main(void){int x;int a[1]; x=x+1;a[99]=x;}");
    BAD("void main(void){int a[2];a;}", "SS-EXPR-10");
    BAD("void main(void){int a[2];(a);}", "SS-EXPR-10");
    BAD("void main(void){int a[2];int x;x=a;}", "SS-STMT-01");
    BAD("void main(void){int a[2];a=1;}", "SS-STMT-01");
    BAD("void main(void){int a[2];if(a);}", "SS-STMT-02");
    BAD("void main(void){int a[2];while(a);}", "SS-STMT-02");
    BAD("void main(void){int a[2];+a;}", "SS-EXPR-06");
    BAD("void main(void){int a[2];a+1;}", "SS-EXPR-08");
    BAD("void main(void){int a[2];++a;}", "SS-EXPR-07");
    BAD("void main(void){++1;}", "SS-EXPR-07");
    BAD("void main(void){int x;++(x+1);}", "SS-EXPR-07");
    BAD("void main(void){++$0x1000;}", "SS-EXPR-07");
    BAD("void main(void){int x;x[0]=1;}", "SS-EXPR-04");
    BAD("void main(void){int a[2];int b[2];a[b]=1;}", "SS-EXPR-04");
    BAD("void f(void){} void main(void){int a[2];a[f()]=1;}", "SS-EXPR-04");
    BAD("void f(void){} void main(void){int x;x=f();}", "SS-STMT-01");
    BAD("void f(void){} void main(void){if(f());}", "SS-STMT-02");
    BAD("void f(void){} void main(void){1+f();}", "SS-EXPR-08");
    BAD("void f(void){} void main(void){!f();}", "SS-EXPR-06");
    BAD("void f(int a){} void main(void){f();}", "SS-EXPR-09");
    BAD("void f(void){} void main(void){f(1);}", "SS-EXPR-09");
    BAD("void f(int a){} void main(void){int a[1];f(a);}", "SS-EXPR-09");
    BAD("void f(int a[1]){} void main(void){int x;f(x);}", "SS-EXPR-09");
    BAD("void f(short a[1]){} void main(void){int a[1];f(a);}", "SS-EXPR-09");
    BAD("void f(void){} void g(int x){} void main(void){g(f());}", "SS-EXPR-09");
    BAD("void main(void){return 1;}", "SS-STMT-04");
    BAD("int f(void){return;} void main(void){}", "SS-STMT-04");
    BAD("int f(void){int a[1];return a;} void main(void){}", "SS-STMT-04");
    BAD("void f(void){} int g(void){return f();} void main(void){}", "SS-STMT-04");
    return true;
}

/* ---------- 结构化流、不可达语句和入口规则 ---------- */
static bool test_flow(void)
{
    GOOD("int f(void){if(1)return 1;} void main(void){}");
    GOOD("int f(void){if(0);else return 1;} void main(void){}");
    GOOD("int f(int x){if(x)return 1;else return 2;} void main(void){}");
    GOOD("int f(void){while(1){}} void main(void){}");
    GOOD("int f(void){while(1){if(0)break;}} void main(void){}");
    GOOD("int f(void){while(1){while(1){break;}}} void main(void){}");
    GOOD("int f(void){while(1){continue;break;}} void main(void){}");
    GOOD("int f(void){while(1){return 1;break;}} void main(void){}");
    GOOD("int f(void){while(0){return 1;}return 2;} void main(void){}");
    GOOD("int g(void){return 1;} int f(void){if(1||g())return 1;} void main(void){}");
    GOOD("int f(void){while(1||$0x1000){}} void main(void){}");
    BAD("int f(void){} void main(void){}", "SS-FLOW-05");
    BAD("int f(int x){if(x)return 1;} void main(void){}", "SS-FLOW-05");
    BAD("int f(void){if(0)return 1;} void main(void){}", "SS-FLOW-05");
    BAD("int f(void){while(0){return 1;}} void main(void){}", "SS-FLOW-05");
    BAD("int f(void){while(1){break;}} void main(void){}", "SS-FLOW-05");
    BAD("int f(int x){while(x){return 1;}} void main(void){}", "SS-FLOW-05");
    BAD("int f(int x){if(x*0)return 1;} void main(void){}", "SS-FLOW-05");
    BAD("void main(void){break;}", "SS-STMT-03");
    BAD("void main(void){return;continue;}", "SS-STMT-03");
    BAD("void main(void){if(0)break;}", "SS-STMT-03");
    BAD("void main(void){while(0)break;continue;}", "SS-STMT-03");
    BAD("void main(void){if(0)missing=1;}", "SS-NAME-01");
    BAD("void main(void){return;return 1;}", "SS-STMT-04");
    BAD("void main(void){int a[2];if(0)a+1;}", "SS-EXPR-08");
    BAD("int x;", "SS-FUNC-02");
    BAD("void main(void);", "SS-FUNC-02");
    BAD("int main(void){return 0;}", "SS-FUNC-02");
    BAD("void main(int x){}", "SS-FUNC-02");
    BAD("void main(void){} void main(void){}", "SS-FUNC-02");
    GOOD("void interruptServer0(void){} void interruptServer1(void); void main(void){}");
    BAD("int interruptServer0(void); void main(void){}", "SS-FUNC-03");
    BAD("void interruptServer1(int x){} void main(void){}", "SS-FUNC-03");
    BAD("void interruptServer0(void){} void main(void){interruptServer0();}", "SS-FUNC-03");
    BAD("void interruptServer0(void){interruptServer0();} void main(void){}", "SS-FUNC-03");
    BAD("void f(void){} void interruptServer0(void){if(0)f();} void main(void){}", "SS-FUNC-04");
    return true;
}

/* ---------- 统一地址访问：目录不是地址白名单 ---------- */
static bool test_mmio(void)
{
    GOOD("void main(void){int x;x=$TEST_RO;$TEST_WO=x;$TEST_RW=$TEST_RW;}");
    GOOD("void main(void){$0x1000=$0xfffffc80;$0xfffffffe=1;$0=2;}");
    GOOD("void main(void){int p;p=0x2001;$p=1;p=0x2000;$p=1;p=0x2002;$p;}");
    BAD("void main(void){$TEST_RO=1;}", "SS-MMIO-03");
    BAD("void main(void){$TEST_WO;}", "SS-MMIO-03");
    BAD("void main(void){$0x2000=1;}", "SS-MMIO-03");
    BAD("void main(void){$0x2002;}", "SS-MMIO-03");
    BAD("void main(void){$TEST_BYTE;}", "SS-MMIO-03");
    BAD("void main(void){$TEST_BYTE=1;}", "SS-MMIO-03");
    BAD("void main(void){$0x1001;}", "SS-MMIO-02");
    BAD("void main(void){$TEST_ODD=1;}", "SS-MMIO-02");
    BAD("void main(void){short p;$p;}", "SS-MMIO-01");
    BAD("void main(void){char p;$p=1;}", "SS-MMIO-01");
    BAD("void main(void){int p[1];$p;}", "SS-MMIO-01");
    BAD("void p(void){} void main(void){$p;}", "SS-NAME-01");
    BAD("void main(void){$4294967294;}", "SS-DECL-03");
    return true;
}

/* ---------- 静态常量事实：位模式精确，不执行源程序 ---------- */
static bool test_constants(void)
{
    static const struct { const char *expression; uint32_t result; } cases[] = {
        {"2147483647+1", UINT32_C(0x80000000)}, {"0xffffffff+1", 0},
        {"0-1", UINT32_MAX}, {"0xffffffff*2", UINT32_C(0xfffffffe)},
        {"-7/3", UINT32_C(0xfffffffe)}, {"-7%3", UINT32_MAX},
        {"-2147483648/-1", UINT32_C(0x80000000)}, {"-2147483648%-1", 0},
        {"1<<33", 2}, {"1<<-1", UINT32_C(0x80000000)},
        {"0x80000000>>1", UINT32_C(0xc0000000)}, {"0x80000000>>>1", UINT32_C(0x40000000)},
        {"0x80000000>>32", UINT32_C(0x80000000)}, {"8>>1", 4},
        {"0xffffffff<0", 1}, {"-1>0", 0}, {"2<=2", 1}, {"3>=4", 0},
        {"1==1", 1}, {"1!=1", 0}, {"5&3", 1}, {"5^3", 6}, {"5|3", 7},
        {"2&&3", 1}, {"0||8", 1}, {"0&&x", 0}, {"1||$0x1000", 1},
        {"+1", 1}, {"!0", 1}, {"!2", 0}, {"~0", UINT32_MAX}, {"(-2147483648)", UINT32_C(0x80000000)}
    };
    size_t index;
    for (index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        Fixture fixture;
        char source[256];
        const AstFunctionDef *function;
        const AstExprStmt *statement;
        const StaticNodeInfo *info;
        CHECK(snprintf(source, sizeof(source), "void main(void){int x;%s;}", cases[index].expression) > 0);
        CHECK(fixture_parse(&fixture, source, false));
        CHECK(fixture_analyze(&fixture));
        function = (const AstFunctionDef *)((const AstTranslationUnit *)fixture.ast.root)->declarations->head->node;
        statement = (const AstExprStmt *)function->body->statements->head->node;
        info = static_node_info(&fixture.analysis, statement->expression);
        if (!info->constant_known || info->constant_bits != cases[index].result)
            fprintf(stderr, "constant mismatch: %s\n", cases[index].expression);
        CHECK(info->constant_known && info->constant_bits == cases[index].result);
        fixture_destroy(&fixture);
    }
    BAD("void main(void){int x;x/(1-1);}", "SS-EXPR-11");
    BAD("void main(void){if(0)1%0;}", "SS-EXPR-11");
    BAD("void main(void){0&&(1/0);}", "SS-EXPR-11");
    BAD("void main(void){1||missing;}", "SS-NAME-01");
    BAD("void f(void){} void main(void){1||f();}", "SS-EXPR-08");
    return true;
}

/* ---------- 旁表、借用关系、幂等性和确定输出 ---------- */
static bool has_conversion(const StaticNodeInfo *info, StaticConversionKind kind)
{
    const StaticConversion *conversion;
    for (conversion = info->conversions; conversion != NULL; conversion = conversion->next)
        if (conversion->kind == kind) return true;
    return false;
}

static bool test_annotations(void)
{
    const char *source = "int global[2147483647]; short f(char c){return c;} "
        "void take(short a[1]){} void relay(short a[2]){take((a));} "
        "void main(void){short s;short a[1];s=f(s);take(a);$0x1000=s;$0x1000;}";
    Fixture fixture;
    FILE *before = tmpfile();
    FILE *after = tmpfile();
    FILE *dump = tmpfile();
    char *before_text;
    char *after_text;
    char *first_dump;
    char *second_dump;
    Fixture independent;
    size_t index;
    unsigned found = 0;
    CHECK(before != NULL && after != NULL && dump != NULL);
    CHECK(fixture_parse(&fixture, source, false));
    CHECK(fixture.ports.count == 0);
    CHECK(ast_print(before, &fixture.ast, fixture.ast.root));
    CHECK(fixture_analyze(&fixture));
    CHECK(ast_print(after, &fixture.ast, fixture.ast.root));
    before_text = read_stream(before); after_text = read_stream(after);
    CHECK(before_text != NULL && after_text != NULL && strcmp(before_text, after_text) == 0);
    free(before_text); free(after_text); fclose(before); fclose(after);
    for (index = 0; index < fixture.analysis.node_count; index++) {
        const StaticNodeInfo *info = &fixture.analysis.nodes[index];
        const NameBinding *binding = name_binding_find(&fixture.names, info->node);
        CHECK(binding != NULL && binding->node == info->node);
        if (info->node->kind == AST_ARRAY_DECL && info->zero_initialized) {
            CHECK(info->object_bytes == UINT64_C(8589934588) && info->array_length == INT32_MAX);
            found |= 1;
        }
        if (info->node->kind == AST_ASSIGN_STMT && has_conversion(info, STATIC_TRUNC_I32_I16)) found |= 2;
        if (info->node->kind == AST_CALL_EXPR && has_conversion(info, STATIC_ARRAY_ADDRESS)) found |= 4;
        if (info->node->kind == AST_CALL_EXPR && has_conversion(info, STATIC_ARRAY_FORWARD)) found |= 8;
        if (info->node->kind == AST_RETURN_STMT && has_conversion(info, STATIC_SEXT_I8_I32) &&
            has_conversion(info, STATIC_TRUNC_I32_I16)) found |= 16;
        if (info->node->kind == AST_ASSIGN_STMT && has_conversion(info, STATIC_VOLATILE_LOW16) &&
            has_conversion(info, STATIC_SEXT_I16_I32)) found |= 32;
        if (info->node->kind == AST_MMIO_READ_EXPR) {
            CHECK(info->volatile_access && !info->constant_known && info->address_known && info->address_bits == 0x1000);
            CHECK(info->type == AST_TYPE_INT && info->category == STATIC_VALUE_RVALUE);
            found |= 64;
        }
        if (info->node->kind == AST_NAME_EXPR && binding->symbol->type == AST_TYPE_SHORT && !binding->symbol->is_array) {
            CHECK(info->type == AST_TYPE_SHORT && info->category == STATIC_VALUE_LVALUE);
            found |= 128;
        }
        if (info->node->kind == AST_FUNCTION_DEF && strcmp(((const AstFunctionDef *)info->node)->name, "main") == 0) {
            CHECK(info->implicit_retvoid && info->flow.available && info->flow.can_fallthrough);
            found |= 256;
        }
        if (info->node->kind == AST_VAR_DECL) CHECK(!info->zero_initialized);
    }
    CHECK(found == 511);
    CHECK(symbol_print(dump, &fixture.ast, &fixture.names));
    CHECK(binding_print(dump, &fixture.names));
    CHECK(type_annotations_print(dump, &fixture.analysis));
    CHECK(flow_summaries_print(dump, &fixture.analysis));
    first_dump = read_stream(dump); CHECK(first_dump != NULL); fclose(dump);
    /* 重复调用不追加转换或诊断；同一棵 AST 可以创建独立分析上下文。 */
    CHECK(name_resolution_run(&fixture.names, &fixture.ast, &fixture.ports));
    CHECK(static_analysis_run(&fixture.analysis));
    dump = tmpfile(); CHECK(dump != NULL);
    CHECK(symbol_print(dump, &fixture.ast, &fixture.names));
    CHECK(binding_print(dump, &fixture.names));
    CHECK(type_annotations_print(dump, &fixture.analysis));
    CHECK(flow_summaries_print(dump, &fixture.analysis));
    second_dump = read_stream(dump); CHECK(second_dump != NULL);
    CHECK(strcmp(first_dump, second_dump) == 0);
    free(second_dump); fclose(dump);
    CHECK(fixture_parse(&independent, source, false) && fixture_analyze(&independent));
    dump = tmpfile(); CHECK(dump != NULL);
    CHECK(symbol_print(dump, &independent.ast, &independent.names));
    CHECK(binding_print(dump, &independent.names));
    CHECK(type_annotations_print(dump, &independent.analysis));
    CHECK(flow_summaries_print(dump, &independent.analysis));
    second_dump = read_stream(dump); CHECK(second_dump != NULL);
    CHECK(strcmp(first_dump, second_dump) == 0);
    free(first_dump); free(second_dump); fclose(dump);
    fixture_destroy(&independent);
    CHECK(static_node_info(&fixture.analysis, NULL) == NULL);
    CHECK(name_binding_find(&fixture.names, NULL) == NULL);
    fixture_destroy(&fixture);

    /* 同名对象不能抢占函数绑定；局部/形参遮蔽也不能改绑成全局对象。 */
    CHECK(fixture_parse(&fixture, "int x;int f(int x){return x;} int g(void){return x;} "
        "void main(void){int x;int f;short s;int p;f=f(x);++s;p=0x2001;$p;}", false));
    CHECK(fixture_analyze(&fixture));
    found = 0;
    for (index = 0; index < fixture.analysis.node_count; index++) {
        const StaticNodeInfo *info = &fixture.analysis.nodes[index];
        const NameBinding *binding = name_binding_find(&fixture.names, info->node);
        if (info->node->kind == AST_NAME_EXPR && strcmp(((const AstNameExpr *)info->node)->name, "x") == 0) {
            found |= binding->symbol->storage == NAME_PARAMETER ? 1 :
                binding->symbol->storage == NAME_GLOBAL ? 2 : 4;
        }
        if (info->node->kind == AST_CALL_EXPR) { CHECK(binding->symbol->kind == NAME_FUNCTION); found |= 8; }
        if (info->node->kind == AST_UNARY_EXPR) {
            CHECK(info->type == AST_TYPE_INT && info->category == STATIC_VALUE_RVALUE && !info->constant_known);
            CHECK(has_conversion(info, STATIC_SEXT_I16_I32) && has_conversion(info, STATIC_TRUNC_I32_I16));
            found |= 16;
        }
        if (info->node->kind == AST_MMIO_READ_EXPR) {
            CHECK(!info->address_known && info->volatile_access && !info->constant_known); found |= 32;
        }
    }
    CHECK(found == 63);
    fixture_destroy(&fixture);
    return true;
}

/* ---------- 目录配置原子替换、诊断位置和资源失败 ---------- */
static bool test_catalog_and_errors(void)
{
    static const char *const invalid[] = {
        "P 0x10 16 nope\n", "P 0x100000000 16 rw\n", "P -1 16 r\n",
        "P 0x20 0 rw\n", "int 0x20 16 r\n", "P 0x20 16 rw extra\n",
        "P 0x20 16 rw\nP 0x22 16 r\n", "P 0x20 16 r\nQ 0x20 16 w\n"
    };
    Fixture fixture;
    PortCatalog catalog;
    StaticAnalysisContext other;
    NameResolutionContext failed_names;
    FILE *stream;
    FILE *diagnostics;
    char *text;
    size_t index;
    CHECK(port_catalog_init(&catalog));
    stream = text_stream("# example, not board map\nPORT_A 0xfffffffe 16 rw\nPORT_B 4096 8 r # note\n");
    CHECK(stream != NULL && port_catalog_load(&catalog, stream, NULL)); fclose(stream);
    CHECK(catalog.count == 2 && port_catalog_find_name(&catalog, "PORT_A")->address == UINT32_C(0xfffffffe));
    CHECK(port_catalog_find_address(&catalog, 4096)->width == 8);
    for (index = 0; index < sizeof(invalid) / sizeof(invalid[0]); index++) {
        stream = text_stream(invalid[index]); CHECK(stream != NULL);
        CHECK(!port_catalog_load(&catalog, stream, NULL)); fclose(stream);
        CHECK(catalog.count == 2 && port_catalog_find_name(&catalog, "PORT_A") != NULL);
    }
    port_catalog_destroy(&catalog);
    CHECK(fixture_parse(&fixture, "void main(void){\n  missing=1;\n  if(0)break;\n  return 1;\n}", false));
    CHECK(!fixture_analyze(&fixture));
    CHECK(has_rule(&fixture, "SS-NAME-01") && has_rule(&fixture, "SS-STMT-03") && has_rule(&fixture, "SS-STMT-04"));
    index = name_diagnostic_count(&fixture.names) + static_diagnostic_count(&fixture.analysis);
    CHECK(!name_resolution_run(&fixture.names, &fixture.ast, &fixture.ports));
    CHECK(!static_analysis_run(&fixture.analysis));
    CHECK(index == name_diagnostic_count(&fixture.names) + static_diagnostic_count(&fixture.analysis));
    diagnostics = tmpfile(); CHECK(diagnostics != NULL);
    CHECK(name_diagnostics_print(diagnostics, &fixture.ast, &fixture.names));
    CHECK(static_diagnostics_print(diagnostics, &fixture.ast, &fixture.analysis));
    text = read_stream(diagnostics); CHECK(text != NULL);
    CHECK(strstr(text, "semantic.mc:2:3: error [SS-NAME-01]") != NULL);
    free(text); fclose(diagnostics);
    CHECK(!static_analysis_context_init(&other, &fixture.ast, &fixture.names, &fixture.ports, PROFILE_BASIC, SIZE_MAX));
    CHECK(other.failed); static_analysis_context_destroy(&other);
    CHECK(name_resolution_context_init(&failed_names, SIZE_MAX));
    CHECK(!name_resolution_run(&failed_names, &fixture.ast, &fixture.ports) && failed_names.failed);
    name_resolution_context_destroy(&failed_names);
    fixture_destroy(&fixture);
    return true;
}

/* 文法不会产生 void 对象；构造器保留结构中立性，语义 API 仍须负责裁定。 */
static bool test_constructed_declarations(void)
{
    Fixture fixture;
    AstTranslationUnit *unit;
    AstFunctionDef *function;
    const SourceSpan span = {1, {1, 1}, {1, 2}};
    CHECK(fixture_parse(&fixture, "void f(void){} void main(void){}", false));
    unit = (AstTranslationUnit *)fixture.ast.root;
    function = (AstFunctionDef *)unit->declarations->head->node;
    CHECK(ast_node_list_append(&fixture.ast, function->parameters,
        (AstNode *)ast_make_param_decl(&fixture.ast, AST_TYPE_VOID, "p", AST_PARAM_SCALAR, NULL, span)));
    CHECK(ast_node_list_append(&fixture.ast, function->body->declarations,
        (AstNode *)ast_make_var_decl(&fixture.ast, AST_TYPE_VOID, "x", span)));
    CHECK(!fixture_analyze(&fixture) && has_rule(&fixture, "SS-DECL-01"));
    CHECK(!fixture.analysis.failed && !fixture.names.failed);
    fixture_destroy(&fixture);
    return true;
}

/* ---------- 深树和大作用域：禁止依赖递归 C 栈或固定容量表 ---------- */
static bool test_deep_and_wide(void)
{
    const size_t count = 12000;
    size_t capacity = count * 64 + 256;
    char *source = malloc(capacity);
    size_t length;
    size_t index;
    Fixture fixture;
    const AstFunctionDef *function;
    const AstExprStmt *statement;
    const StaticNodeInfo *info;
    CHECK(source != NULL);
    length = (size_t)snprintf(source, capacity, "void main(void){0");
    for (index = 0; index < count; index++) { memcpy(source + length, "+1", 2); length += 2; }
    memcpy(source + length, ";}", 3);
    CHECK(fixture_parse(&fixture, source, false) && fixture_analyze(&fixture));
    function = (const AstFunctionDef *)((const AstTranslationUnit *)fixture.ast.root)->declarations->head->node;
    statement = (const AstExprStmt *)function->body->statements->head->node;
    info = static_node_info(&fixture.analysis, statement->expression);
    CHECK(info->constant_known && info->constant_bits == count);
    fixture_destroy(&fixture);
    length = (size_t)snprintf(source, capacity, "int global;void main(void){");
    for (index = 0; index < count; index++) {
        int written = snprintf(source + length, capacity - length, "int v%zu;", index);
        CHECK(written > 0 && (size_t)written < capacity - length); length += (size_t)written;
    }
    for (index = 0; index < count; index++) {
        int written = snprintf(source + length, capacity - length, "v%zu=global;", index);
        CHECK(written > 0 && (size_t)written < capacity - length); length += (size_t)written;
    }
    memcpy(source + length, "}", 2);
    CHECK(fixture_parse(&fixture, source, false) && fixture_analyze(&fixture));
    CHECK(fixture.names.symbol_count == count + 2);
    fixture_destroy(&fixture); free(source);
    return true;
}

int main(void)
{
    static const struct { const char *name; bool (*run)(void); } tests[] = {
        {"names and scopes", test_names}, {"declarations and literals", test_declarations},
        {"types and conversions", test_types}, {"flow and entry rules", test_flow},
        {"MMIO and port permissions", test_mmio}, {"32-bit static constants", test_constants},
        {"annotations and immutable AST", test_annotations}, {"catalog and failure paths", test_catalog_and_errors},
        {"constructed declarations", test_constructed_declarations}, {"deep tree and wide scope", test_deep_and_wide}
    };
    size_t index;
    for (index = 0; index < sizeof(tests) / sizeof(tests[0]); index++) {
        if (!tests[index].run()) { fprintf(stderr, "FAIL: %s\n", tests[index].name); return EXIT_FAILURE; }
        printf("PASS: %s\n", tests[index].name);
    }
    printf("semantic: %zu groups, %zu acceptance/rejection cases, 32 constant cases passed\n",
           sizeof(tests) / sizeof(tests[0]), source_case_count);
    return EXIT_SUCCESS;
}
