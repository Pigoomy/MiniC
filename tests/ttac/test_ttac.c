/**
 * MiniC TTAC 降低、合法性验证（TV-*）与五项机器无关局部优化回归测试
 *
 * 使用独立 CHECK 宏，在 Debug (-O0 -g3) 与 Release (-O2 -DNDEBUG) 配置下均保持有效检查。
 */
#include "parser.h"
#include "ast_print.h"
#include "type_check.h"
#include "ttac_lower.h"
#include "ttac_validate.h"
#include "ttac_opt.h"
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __func__, __LINE__, #condition); \
    return false; \
} } while (0)

typedef struct TtacFixture {
    AstContext ast;
    PortCatalog ports;
    NameResolutionContext names;
    StaticAnalysisContext analysis;
    TtacContext ttac;
} TtacFixture;

static SourceSpan empty_span(void)
{
    return (SourceSpan){0, {0, 0}, {0, 0}};
}

static FILE *text_stream(const char *text)
{
    FILE *stream = tmpfile();
    size_t length = strlen(text);
    if (stream == NULL) return NULL;
    if (fwrite(text, 1, length, stream) != length || fseek(stream, 0, SEEK_SET) != 0) {
        fclose(stream);
        return NULL;
    }
    return stream;
}

static char *read_stream(FILE *stream)
{
    long length;
    char *text;
    if (fflush(stream) != 0 || fseek(stream, 0, SEEK_END) != 0 || (length = ftell(stream)) < 0)
        return NULL;
    text = malloc((size_t)length + 1);
    if (text == NULL) return NULL;
    rewind(stream);
    if (fread(text, 1, (size_t)length, stream) != (size_t)length) {
        free(text);
        return NULL;
    }
    text[length] = '\0';
    return text;
}

static char *module_to_string(const TtacModule *module)
{
    FILE *stream = tmpfile();
    char *text;
    if (stream == NULL) return NULL;
    if (!ttac_module_print(stream, module)) {
        fclose(stream);
        return NULL;
    }
    text = read_stream(stream);
    fclose(stream);
    return text;
}

static char *ast_to_string(const AstContext *ast)
{
    FILE *stream = tmpfile();
    char *text;
    if (stream == NULL) return NULL;
    if (!ast_print(stream, ast, ast->root)) {
        fclose(stream);
        return NULL;
    }
    text = read_stream(stream);
    fclose(stream);
    return text;
}

static void fixture_destroy(TtacFixture *fx)
{
    ttac_context_destroy(&fx->ttac);
    static_analysis_context_destroy(&fx->analysis);
    name_resolution_context_destroy(&fx->names);
    port_catalog_destroy(&fx->ports);
    ast_context_destroy(&fx->ast);
}

static bool fixture_compile(TtacFixture *fx, const char *source)
{
    FILE *input;
    MinicParseStatus status;
    TtacValidationResult validation;

    memset(fx, 0, sizeof(*fx));
    if (!ast_context_init(&fx->ast, 0) ||
        !port_catalog_init_minisys_rv(&fx->ports) ||
        !port_catalog_add(&fx->ports, "PORT_IN", 0xFFFFFC70u, 16, true, false) ||
        !port_catalog_add(&fx->ports, "PORT_OUT", 0xFFFFFC60u, 16, false, true) ||
        !port_catalog_add(&fx->ports, "PORT_RW", 0xFFFFFC20u, 16, true, true) ||
        !name_resolution_context_init(&fx->names, 0)) {
        return false;
    }

    input = text_stream(source);
    if (input == NULL) return false;
    status = minic_parse_stream(&fx->ast, input, "ttac_test.mc");
    fclose(input);
    if (status != MINIC_PARSE_OK) return false;

    if (!name_resolution_run(&fx->names, &fx->ast, &fx->ports)) return false;
    if (!static_analysis_context_init(&fx->analysis, &fx->ast, &fx->names,
                                      &fx->ports, PROFILE_STANDARD, 0)) return false;
    if (!static_analysis_run(&fx->analysis)) return false;
    if (!ttac_context_init(&fx->ttac, &fx->ast, &fx->names, &fx->analysis, 0)) return false;
    if (!ttac_lower_translation_unit(&fx->ttac, "minic")) return false;
    if (!ttac_module_validate(&fx->ttac, &validation)) {
        fprintf(stderr, "canonical validation failed [%s]: %s\n",
                ttac_validation_code_text(validation.code),
                validation.message != NULL ? validation.message : "");
        return false;
    }
    return true;
}

static size_t count_substring(const char *haystack, const char *needle)
{
    size_t count = 0;
    size_t nlen = strlen(needle);
    const char *cursor = haystack;
    if (nlen == 0) return 0;
    while ((cursor = strstr(cursor, needle)) != NULL) {
        count++;
        cursor += nlen;
    }
    return count;
}

/* ---------- 1. 规范化降低、求值顺序与名字改编测试 ---------- */
static bool test_canonical_lowering(void)
{
    TtacFixture fx;
    char *ast_before;
    char *ast_after;
    char *text;

    /* 1.1 双命名空间全局对象/函数同名改编（TV-NAME-03）与外部函数声明 */
    CHECK(fixture_compile(&fx,
        "int f;\n"
        "short ext(char c, short buf[4]);\n"
        "int f(void) { return 7; }\n"
        "void main(void) {\n"
        "    short arr[4];\n"
        "    f = f() + ext(1, arr);\n"
        "}\n"));
    ast_before = ast_to_string(&fx.ast);
    CHECK(ast_before != NULL);
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    CHECK(strstr(text, "module minic\n") != NULL);
    CHECK(strstr(text, "global @global.f : i32, zero\n") != NULL);
    CHECK(strstr(text, "declare func @ext(%arg.c:i8, %arg.buf:addr<i16>) -> i16\n") != NULL);
    CHECK(strstr(text, "define func @f() -> i32 {\n") != NULL);
    CHECK(strstr(text, "arraydecay.i16 &arr:addr<array[4] of i16>") != NULL);
    CHECK(strstr(text, "trunc.i32.i8 1:i32") != NULL);
    CHECK(strstr(text, "store.i32 ") != NULL && strstr(text, "@global.f:addr<i32>") != NULL);
    CHECK(ttac_optimize_module(&fx.ttac, TTAC_OPT_ALL, NULL));
    ast_after = ast_to_string(&fx.ast);
    CHECK(ast_after != NULL && strcmp(ast_before, ast_after) == 0);
    free(ast_before);
    free(ast_after);
    free(text);
    fixture_destroy(&fx);

    /* 1.2 边界常量十进制补码格式、算术右移 vs 逻辑右移、窄形参局部对象化与数组形参直接寻址 */
    CHECK(fixture_compile(&fx,
        "char narrow(char c, short s[2]) {\n"
        "    int x;\n"
        "    x = -2147483648;\n"
        "    x = x + 0x80000000 + 0xffffffff;\n"
        "    x = (x >> 2) + (x >>> 2);\n"
        "    s[1] = c;\n"
        "    return s[1];\n"
        "}\n"
        "void main(void) {\n"
        "    $PORT_OUT = $PORT_IN + $0xfffffc20;\n"
        "}\n"));
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    CHECK(strstr(text, "0x") == NULL && strstr(text, "0X") == NULL);
    CHECK(strstr(text, "-2147483648:i32") != NULL);
    CHECK(strstr(text, "-1:i32") != NULL);
    CHECK(strstr(text, "ashr.i32") != NULL);
    CHECK(strstr(text, "lshr.i32") != NULL);
    CHECK(strstr(text, "local &c : i8\n") != NULL);
    CHECK(strstr(text, "local &s ") == NULL); /* 数组形参绝不能生成 local &s */
    CHECK(strstr(text, "indexaddr.i16 %arg.s:addr<i16>, 1:i32") != NULL);
    CHECK(strstr(text, "volatile_load16 -912:i32") != NULL);
    CHECK(strstr(text, "volatile_load16 -992:i32") != NULL);
    CHECK(strstr(text, "volatile_store16 -928:i32") != NULL);
    free(text);
    fixture_destroy(&fx);

    /* 1.3 求值顺序保证：a[idx_fn()] = val_fn()、++a[idx_fn()] 单次求值、嵌套调用 param 连续性 */
    CHECK(fixture_compile(&fx,
        "int a[8];\n"
        "int dyn_addr;\n"
        "int idx_fn(void) { return 1; }\n"
        "int val_fn(void) { return 2; }\n"
        "int combine(int p, int q) { return p + q; }\n"
        "void main(void) {\n"
        "    int r;\n"
        "    a[idx_fn()] = val_fn();\n"
        "    $dyn_addr = val_fn();\n"
        "    r = ++a[idx_fn()];\n"
        "    r = combine(idx_fn(), val_fn());\n"
        "}\n"));
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    {
        const char *main_pos = strstr(text, "define func @main() -> void");
        const char *first_idx_call;
        const char *first_val_call;
        const char *dyn_load;
        const char *second_val_call;
        CHECK(main_pos != NULL);
        first_idx_call = strstr(main_pos, "call.i32 @idx_fn, argc=0");
        first_val_call = strstr(main_pos, "call.i32 @val_fn, argc=0");
        CHECK(first_idx_call != NULL && first_val_call != NULL);
        CHECK(first_idx_call < first_val_call); /* 左侧下标先于右侧值求值 */
        dyn_load = strstr(first_val_call + 1, "load.i32 @dyn_addr:addr<i32>");
        second_val_call = strstr(first_val_call + 1, "call.i32 @val_fn, argc=0");
        CHECK(dyn_load != NULL && second_val_call != NULL && dyn_load < second_val_call);
        /* main 中 idx_fn 只在 a[idx_fn()]=...、++a[idx_fn()]、combine(idx_fn(),...) 各调用一次，共 3 次 */
        CHECK(count_substring(main_pos, "call.i32 @idx_fn, argc=0") == 3);
    }
    free(text);
    fixture_destroy(&fx);

    /* 1.4 短路控制流（&&、||、!）与循环/静态不落出非 void 函数、中断函数 */
    CHECK(fixture_compile(&fx,
        "int spin(void) { while (1) { } }\n"
        "void interruptServer0(void) { $PORT_OUT = 1; }\n"
        "void main(void) {\n"
        "    int x;\n"
        "    int y;\n"
        "    x = 0;\n"
        "    if (x && $PORT_IN) { y = 1; } else { y = 2; }\n"
        "    y = (x || $PORT_IN) + !(x < y);\n"
        "    while (x < 4) {\n"
        "        ++x;\n"
        "        if (x == 2) continue;\n"
        "        if (x == 3) break;\n"
        "    }\n"
        "}\n"));
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    CHECK(strstr(text, "and.rhs.") != NULL);
    CHECK(strstr(text, "or.rhs.") != NULL);
    CHECK(strstr(text, "local &logic.1 : i32\n") != NULL);
    CHECK(strstr(text, "while.cond.") != NULL && strstr(text, "while.body.") != NULL &&
          strstr(text, "while.end.") != NULL);
    CHECK(strstr(text, "define func @interruptServer0() -> void") != NULL);
    free(text);
    fixture_destroy(&fx);

    return true;
}

/* ---------- 2. 验证器（TV-*）逐条负例与模式边界测试 ---------- */
static void init_minimal_valid_module(TtacContext *ctx, TtacFunction **main_out,
                                      TtacBlock **entry_out)
{
    TtacModule *mod;
    TtacFunction *fn;
    TtacBlock *entry;
    TtacInst ret;

    ttac_context_init(ctx, NULL, NULL, NULL, 0);
    mod = ttac_module_create(ctx, "valid");
    fn = ttac_module_add_function(ctx, mod, "main", ttac_type_void(), true, empty_span());
    entry = ttac_function_add_block(ctx, fn, "entry");
    memset(&ret, 0, sizeof(ret));
    ret.opcode = TTAC_OP_RETVOID;
    ttac_block_append_inst(ctx, entry, &ret);
    if (main_out != NULL) *main_out = fn;
    if (entry_out != NULL) *entry_out = entry;
}

static bool expect_invalid(const TtacModule *mod, TtacValidationMode mode,
                           TtacValidationCode expected)
{
    TtacValidationResult res;
    bool ok = ttac_module_validate_mode(mod, mode, &res);
    if (ok || res.code != expected) {
        fprintf(stderr, "validator expected %s, got %s (%s)\n",
                ttac_validation_code_text(expected),
                ttac_validation_code_text(res.code),
                res.message != NULL ? res.message : "accepted");
        return false;
    }
    return true;
}

static bool test_validator_rules(void)
{
    TtacContext ctx;
    TtacFunction *main_fn;
    TtacBlock *entry;
    TtacValidationResult res;

    /* 基线最小合法模块 */
    init_minimal_valid_module(&ctx, &main_fn, &entry);
    CHECK(ttac_module_validate_mode(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, &res));
    ttac_context_destroy(&ctx);

    /* TV-NAME-01：使用未定义临时值 & 跨非支配分支使用临时值 */
    {
        TtacBlock *b_then;
        TtacBlock *b_else;
        TtacBlock *b_join;
        TtacInst inst;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_module_add_global(&ctx, ctx.module, "g", "g", ttac_type_i32(),
                               TTAC_GLOBAL_INIT_ZERO, ttac_operand_none(), empty_span());
        ttac_block_clear_insts(entry);
        b_then = ttac_function_add_block(&ctx, main_fn, "b.then");
        b_else = ttac_function_add_block(&ctx, main_fn, "b.else");
        b_join = ttac_function_add_block(&ctx, main_fn, "b.join");

        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_BR;
        inst.operands[0] = ttac_operand_const(ttac_type_i1(), 1);
        inst.operands[1] = ttac_operand_label("b.then");
        inst.operands[2] = ttac_operand_label("b.else");
        inst.operand_count = 3;
        ttac_block_append_inst(&ctx, entry, &inst);

        /* %t1 只在 b.then 中定义，却在非受其支配的汇合块 b.join 中使用！ */
        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_ADD;
        inst.op_type = ttac_type_i32();
        inst.result = ttac_operand_temp("t1", 1, ttac_type_i32());
        inst.operands[0] = ttac_operand_const(ttac_type_i32(), 1);
        inst.operands[1] = ttac_operand_const(ttac_type_i32(), 2);
        inst.operand_count = 2;
        ttac_block_append_inst(&ctx, b_then, &inst);

        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_JMP;
        inst.operands[0] = ttac_operand_label("b.join");
        inst.operand_count = 1;
        ttac_block_append_inst(&ctx, b_then, &inst);
        ttac_block_append_inst(&ctx, b_else, &inst);

        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_STORE;
        inst.op_type = ttac_type_i32();
        inst.operands[0] = ttac_operand_temp("t1", 1, ttac_type_i32());
        inst.operands[1] = ttac_operand_global_addr("g", ttac_type_i32());
        inst.operand_count = 2;
        ttac_block_append_inst(&ctx, b_join, &inst);

        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, b_join, &inst);

        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_NAME_01));
        ttac_context_destroy(&ctx);
    }

    /* TV-NAME-02：同一临时值重复定义 */
    {
        TtacInst add;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_block_clear_insts(entry);
        memset(&add, 0, sizeof(add));
        add.opcode = TTAC_OP_ADD;
        add.op_type = ttac_type_i32();
        add.result = ttac_operand_temp("t1", 1, ttac_type_i32());
        add.operands[0] = ttac_operand_const(ttac_type_i32(), 1);
        add.operands[1] = ttac_operand_const(ttac_type_i32(), 2);
        add.operand_count = 2;
        ttac_block_append_inst(&ctx, entry, &add);
        ttac_block_append_inst(&ctx, entry, &add);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_NAME_02));
        ttac_context_destroy(&ctx);
    }

    /* TV-NAME-03：模块级 @main 全局对象与函数重名 */
    {
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_module_add_global(&ctx, ctx.module, "main", "main", ttac_type_i32(),
                               TTAC_GLOBAL_INIT_ZERO, ttac_operand_none(), empty_span());
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_NAME_03));
        ttac_context_destroy(&ctx);
    }

    /* TV-NAME-04：local &a : addr<i32> 非法局部对象类型 */
    {
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_function_add_local(&ctx, main_fn, "bad_ptr",
                                ttac_type_addr(ttac_type_i32()), false, false, empty_span());
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_NAME_04));
        ttac_context_destroy(&ctx);
    }

    /* TV-TYPE-01：store.i32 写入 &s:addr<i16> */
    {
        TtacInst st;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_function_add_local(&ctx, main_fn, "s", ttac_type_i16(), false, false, empty_span());
        ttac_block_clear_insts(entry);
        memset(&st, 0, sizeof(st));
        st.opcode = TTAC_OP_STORE;
        st.op_type = ttac_type_i32();
        st.operands[0] = ttac_operand_const(ttac_type_i32(), 1);
        st.operands[1] = ttac_operand_local_addr("s", ttac_type_i16());
        st.operand_count = 2;
        ttac_block_append_inst(&ctx, entry, &st);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_TYPE_01));
        ttac_context_destroy(&ctx);
    }

    /* TV-TYPE-02：ashr 不允许 i16 运算 */
    {
        TtacInst sh;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_block_clear_insts(entry);
        memset(&sh, 0, sizeof(sh));
        sh.opcode = TTAC_OP_ASHR;
        sh.op_type = ttac_type_i16();
        sh.result = ttac_operand_temp("t1", 1, ttac_type_i16());
        sh.operands[0] = ttac_operand_const(ttac_type_i16(), 4);
        sh.operands[1] = ttac_operand_const(ttac_type_i16(), 1);
        sh.operand_count = 2;
        ttac_block_append_inst(&ctx, entry, &sh);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_TYPE_02));
        ttac_context_destroy(&ctx);
    }

    /* TV-TYPE-03 与 TV-NORM-03：非法转换 sext.i8.i16；zext.i8.i32 在 canonical 拒绝、generic 接受 */
    {
        TtacInst conv;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_block_clear_insts(entry);
        memset(&conv, 0, sizeof(conv));
        conv.opcode = TTAC_OP_SEXT;
        conv.src_type = ttac_type_i8();
        conv.op_type = ttac_type_i16();
        conv.result = ttac_operand_temp("t1", 1, ttac_type_i16());
        conv.operands[0] = ttac_operand_const(ttac_type_i8(), 1);
        conv.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &conv);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_GENERIC, TTAC_TV_TYPE_03));

        /* 改为 zext.i8.i32：通用 TTAC 合法，MiniC 规范化输出模式按 TV-NORM-03 拒绝 */
        entry->first_inst->opcode = TTAC_OP_ZEXT;
        entry->first_inst->op_type = ttac_type_i32();
        entry->first_inst->result.type = ttac_type_i32();
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_NORM_03));
        CHECK(ttac_module_validate_mode(ctx.module, TTAC_VALIDATE_GENERIC, &res));
        ttac_context_destroy(&ctx);
    }

    /* TV-TYPE-04：超界常量 300:i8 与 2:i1 */
    {
        TtacInst cp;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_block_clear_insts(entry);
        memset(&cp, 0, sizeof(cp));
        cp.opcode = TTAC_OP_COPY;
        cp.op_type = ttac_type_i8();
        cp.result = ttac_operand_temp("t1", 1, ttac_type_i8());
        cp.operands[0] = ttac_operand_const(ttac_type_i8(), 300);
        cp.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &cp);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_GENERIC, TTAC_TV_TYPE_04));
        ttac_context_destroy(&ctx);
    }

    /* TV-ADDR-01 与 TV-ADDR-02：indexaddr 非 i32 下标，arraydecay 再次作用于 addr<i32> */
    {
        TtacInst inst;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_function_add_local(&ctx, main_fn, "arr",
                                ttac_type_array(TTAC_TYPE_I32, 4), false, false, empty_span());
        ttac_block_clear_insts(entry);
        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_INDEXADDR;
        inst.op_type = ttac_type_i32();
        inst.result = ttac_operand_temp("p1", 1, ttac_type_addr(ttac_type_i32()));
        inst.operands[0] = ttac_operand_local_addr("arr", ttac_type_array(TTAC_TYPE_I32, 4));
        inst.operands[1] = ttac_operand_const(ttac_type_i16(), 0); /* 非 i32 下标 */
        inst.operand_count = 2;
        ttac_block_append_inst(&ctx, entry, &inst);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_ADDR_01));

        /* 修正 indexaddr 后对 %p1:addr<i32> 执行 arraydecay -> TV-ADDR-02 */
        entry->first_inst->operands[1] = ttac_operand_const(ttac_type_i32(), 0);
        ttac_block_clear_insts(entry);
        inst.operands[1] = ttac_operand_const(ttac_type_i32(), 0);
        ttac_block_append_inst(&ctx, entry, &inst);
        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_ARRAYDECAY;
        inst.op_type = ttac_type_i32();
        inst.result = ttac_operand_temp("p2", 2, ttac_type_addr(ttac_type_i32()));
        inst.operands[0] = ttac_operand_temp("p1", 1, ttac_type_addr(ttac_type_i32()));
        inst.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &inst);
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_ADDR_02));
        ttac_context_destroy(&ctx);
    }

    /* TV-CFG-01, TV-CFG-02, TV-CFG-03 */
    {
        TtacInst inst;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_block_clear_insts(entry);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_CFG_02));

        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_JMP;
        inst.operands[0] = ttac_operand_label("missing.label");
        inst.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &inst);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_CFG_01));

        ttac_block_clear_insts(entry);
        memset(&inst, 0, sizeof(inst));
        inst.opcode = TTAC_OP_RET;
        inst.op_type = ttac_type_i32();
        inst.operands[0] = ttac_operand_const(ttac_type_i32(), 0);
        inst.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &inst);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_CFG_03));
        ttac_context_destroy(&ctx);
    }

    /* TV-CALL-01, TV-CALL-02, TV-CALL-04 */
    {
        TtacFunction *helper;
        TtacInst p1;
        TtacInst sep;
        TtacInst call;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        helper = ttac_module_add_function(&ctx, ctx.module, "helper", ttac_type_void(), false, empty_span());
        ttac_function_add_param(&ctx, helper, "arg.x", "x", ttac_type_i32(), empty_span());

        ttac_block_clear_insts(entry);
        memset(&p1, 0, sizeof(p1));
        p1.opcode = TTAC_OP_PARAM;
        p1.op_type = ttac_type_i32();
        p1.operands[0] = ttac_operand_const(ttac_type_i32(), 10);
        p1.operand_count = 1;
        p1.index_or_argc = 1;
        ttac_block_append_inst(&ctx, entry, &p1);

        /* 在 param.1 与 call 之间穿插普通指令 -> TV-CALL-02 */
        memset(&sep, 0, sizeof(sep));
        sep.opcode = TTAC_OP_ADD;
        sep.op_type = ttac_type_i32();
        sep.result = ttac_operand_temp("t1", 1, ttac_type_i32());
        sep.operands[0] = ttac_operand_const(ttac_type_i32(), 1);
        sep.operands[1] = ttac_operand_const(ttac_type_i32(), 2);
        sep.operand_count = 2;
        ttac_block_append_inst(&ctx, entry, &sep);

        memset(&call, 0, sizeof(call));
        call.opcode = TTAC_OP_CALL;
        call.op_type = ttac_type_void();
        call.operands[0] = ttac_operand_func_sym("helper");
        call.operand_count = 1;
        call.index_or_argc = 1;
        ttac_block_append_inst(&ctx, entry, &call);

        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_CALL_02));

        /* 去除穿插指令但传入错误类型 i16 -> TV-CALL-01 */
        ttac_block_clear_insts(entry);
        p1.op_type = ttac_type_i16();
        p1.operands[0] = ttac_operand_const(ttac_type_i16(), 10);
        ttac_block_append_inst(&ctx, entry, &p1);
        ttac_block_append_inst(&ctx, entry, &call);
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_CALL_01));

        /* 普通函数调用 interruptServer0 -> TV-CALL-04 */
        ttac_module_add_function(&ctx, ctx.module, "interruptServer0", ttac_type_void(), false, empty_span());
        ttac_block_clear_insts(entry);
        call.operands[0] = ttac_operand_func_sym("interruptServer0");
        call.index_or_argc = 0;
        ttac_block_append_inst(&ctx, entry, &call);
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_CALL_04));
        ttac_context_destroy(&ctx);
    }

    /* TV-INIT-02 vs TV-INIT-03 与 TV-EFFECT-01 */
    {
        TtacInst vload;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_module_add_global(&ctx, ctx.module, "g_const", "g_const", ttac_type_i32(),
                               TTAC_GLOBAL_INIT_CONST,
                               ttac_operand_const(ttac_type_i32(), 42), empty_span());
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_INIT_02));
        CHECK(ttac_module_validate_mode(ctx.module, TTAC_VALIDATE_GENERIC, &res));

        /* 数组非零常量初始化在通用 TTAC 模式下同样违反 TV-INIT-03 */
        ttac_module_add_global(&ctx, ctx.module, "g_arr", "g_arr",
                               ttac_type_array(TTAC_TYPE_I32, 2),
                               TTAC_GLOBAL_INIT_CONST,
                               ttac_operand_const(ttac_type_i32(), 1), empty_span());
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_GENERIC, TTAC_TV_INIT_03));
        ttac_context_destroy(&ctx);

        /* TV-EFFECT-01：奇数常量地址 volatile_load16 */
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_block_clear_insts(entry);
        memset(&vload, 0, sizeof(vload));
        vload.opcode = TTAC_OP_VOLATILE_LOAD16;
        vload.op_type = ttac_type_i32();
        vload.result = ttac_operand_temp("t1", 1, ttac_type_i32());
        vload.operands[0] = ttac_operand_const(ttac_type_i32(), 0x2001);
        vload.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &vload);
        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);
        CHECK(expect_invalid(ctx.module, TTAC_VALIDATE_MINIC_CANONICAL, TTAC_TV_EFFECT_01));
        ttac_context_destroy(&ctx);
    }

    return true;
}

/* ---------- 3. 五项局部优化独立开关、组合效果与副作用边界测试 ---------- */
static bool test_optimizations(void)
{
    TtacFixture fx;
    TtacOptStats stats;
    char *text;

    /* 3.1 局部标量存储前向传播（单独开关 + call/volatile_store16 屏障失效） */
    CHECK(fixture_compile(&fx,
        "int barrier(void) { return 9; }\n"
        "int f(int a) {\n"
        "    int x;\n"
        "    int y;\n"
        "    x = a;\n"
        "    y = x;\n"
        "    barrier();\n"
        "    y = y + x;\n"
        "    return y;\n"
        "}\n"
        "void main(void) { f(3); }\n"));
    CHECK(ttac_optimize_module(&fx.ttac, TTAC_OPT_MEM_FORWARD | TTAC_OPT_DCE, &stats));
    CHECK(stats.mem_forwarded >= 3);
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    /* call @barrier 之前对 &a、&x 的读取已被前向传播消除；call 之后由于屏障失效仍保留对 &y 与 &x 的 load */
    CHECK(strstr(text, "store.i32 %arg.a:i32, &x:addr<i32>") != NULL);
    CHECK(strstr(text, "store.i32 %arg.a:i32, &y:addr<i32>") != NULL);
    CHECK(count_substring(text, "load.i32 &x:addr<i32>") == 1);
    CHECK(count_substring(text, "load.i32 &y:addr<i32>") == 1);
    free(text);
    fixture_destroy(&fx);

    /* 3.2 常量折叠、窄类型截断/符号扩展折叠、代数恒等式与乘 2^k 移位强度削弱 */
    CHECK(fixture_compile(&fx,
        "int g;\n"
        "int calc(int v) {\n"
        "    char c;\n"
        "    int t;\n"
        "    c = 255;\n"
        "    t = c + (0x7fffffff + 1) - (-2147483648);\n"
        "    t = ((v + 0) * 16) + (v - v) + (v ^ v) + ((0x80000000 >> 31) + (0x80000000 >>> 31));\n"
        "    return t;\n"
        "}\n"
        "void main(void) {\n"
        "    if (3 < 5) { g = calc(7); } else { g = 0; }\n"
        "}\n"));
    CHECK(ttac_optimize_module(&fx.ttac,
                               TTAC_OPT_MEM_FORWARD | TTAC_OPT_CONST_FOLD | TTAC_OPT_DCE,
                               &stats));
    CHECK(stats.const_folded > 0 && stats.algebraic_simplified > 0 && stats.dce_removed > 0);
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    /* (v + 0) * 16 化简为 shl.i32 %arg.v:i32, 4:i32；(0x80000000>>31)+(0x80000000>>>31) = -1 + 1 = 0 */
    CHECK(strstr(text, "shl.i32 %arg.v:i32, 4:i32") != NULL);
    CHECK(strstr(text, "mul.i32") == NULL);
    /* main 中的常量条件 br (3 < 5) 已折叠为无条件 jmp if.then.1 */
    CHECK(strstr(text, "jmp if.then.1") != NULL);
    free(text);
    fixture_destroy(&fx);

    /* 3.3 复制传播（Copy Propagation）独立开关测试 */
    {
        TtacContext ctx;
        TtacFunction *main_fn;
        TtacBlock *entry;
        TtacInst cp1;
        TtacInst cp2;
        TtacInst st;
        TtacInst ret;
        init_minimal_valid_module(&ctx, &main_fn, &entry);
        ttac_module_add_global(&ctx, ctx.module, "out", "out", ttac_type_i32(),
                               TTAC_GLOBAL_INIT_ZERO, ttac_operand_none(), empty_span());
        ttac_block_clear_insts(entry);

        memset(&cp1, 0, sizeof(cp1));
        cp1.opcode = TTAC_OP_COPY;
        cp1.op_type = ttac_type_i32();
        cp1.result = ttac_operand_temp("t1", 1, ttac_type_i32());
        cp1.operands[0] = ttac_operand_const(ttac_type_i32(), 99);
        cp1.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &cp1);

        memset(&cp2, 0, sizeof(cp2));
        cp2.opcode = TTAC_OP_COPY;
        cp2.op_type = ttac_type_i32();
        cp2.result = ttac_operand_temp("t2", 2, ttac_type_i32());
        cp2.operands[0] = ttac_operand_temp("t1", 1, ttac_type_i32());
        cp2.operand_count = 1;
        ttac_block_append_inst(&ctx, entry, &cp2);

        memset(&st, 0, sizeof(st));
        st.opcode = TTAC_OP_STORE;
        st.op_type = ttac_type_i32();
        st.operands[0] = ttac_operand_temp("t2", 2, ttac_type_i32());
        st.operands[1] = ttac_operand_global_addr("out", ttac_type_i32());
        st.operand_count = 2;
        ttac_block_append_inst(&ctx, entry, &st);

        memset(&ret, 0, sizeof(ret));
        ret.opcode = TTAC_OP_RETVOID;
        ttac_block_append_inst(&ctx, entry, &ret);

        CHECK(ttac_optimize_module(&ctx, TTAC_OPT_COPY_PROP | TTAC_OPT_DCE, &stats));
        CHECK(stats.copies_propagated == 2 && stats.dce_removed == 2);
        text = module_to_string(ctx.module);
        CHECK(text != NULL);
        CHECK(strstr(text, "copy.i32") == NULL);
        CHECK(strstr(text, "store.i32 99:i32, @out:addr<i32>") != NULL);
        free(text);
        ttac_context_destroy(&ctx);
    }

    /* 3.4 公共子表达式消除（交换律 a+b/b+a、关系对偶 a<b/b>a、数组 indexaddr 复用） */
    CHECK(fixture_compile(&fx,
        "int arr[10];\n"
        "int cse_demo(int a, int b, int i) {\n"
        "    int p;\n"
        "    int q;\n"
        "    int cmp;\n"
        "    arr[i] = arr[i] + 1;\n"
        "    p = (a + b) * (b + a);\n"
        "    q = (a + b);\n"
        "    cmp = (a < b) + (b > a);\n"
        "    return p + q + cmp;\n"
        "}\n"
        "void main(void) { cse_demo(2, 5, 3); }\n"));
    CHECK(ttac_optimize_module(&fx.ttac, TTAC_OPT_ALL, &stats));
    CHECK(stats.cse_eliminated >= 4);
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    /* arr[i] 的 indexaddr、a+b、a<b 在 cse_demo 中各只保留 1 条！ */
    CHECK(count_substring(text, "indexaddr.i32 @arr:addr<array[10] of i32>") == 1);
    CHECK(count_substring(text, "icmp.slt.i32") == 1 && count_substring(text, "icmp.sgt.i32") == 0);
    free(text);
    fixture_destroy(&fx);

    /* 3.5 可观察副作用与动态除零严格保持（TV-EFFECT-03）：
     *   - 两次相同地址的 volatile_load16 绝不能被 CSE 合并；
     *   - 结果未使用的 volatile_load16、函数调用与动态除数的 sdiv/srem 绝不能被 DCE 删除！
     */
    CHECK(fixture_compile(&fx,
        "int side_fn(void) { $PORT_OUT = 7; return 1; }\n"
        "int hazard(int x, int y) {\n"
        "    int v;\n"
        "    $PORT_IN;\n"
        "    v = $PORT_IN + $PORT_IN;\n"
        "    side_fn();\n"
        "    x / y;\n"
        "    return v;\n"
        "}\n"
        "void main(void) { hazard(10, 2); }\n"));
    CHECK(ttac_optimize_module(&fx.ttac, TTAC_OPT_ALL, &stats));
    text = module_to_string(fx.ttac.module);
    CHECK(text != NULL);
    CHECK(count_substring(text, "volatile_load16 -912:i32") == 3);
    CHECK(count_substring(text, "call.i32 @side_fn, argc=0") == 1);
    CHECK(count_substring(text, "sdiv.i32") == 1);
    free(text);
    fixture_destroy(&fx);

    return true;
}

int main(void)
{
    if (!test_canonical_lowering()) return 1;
    if (!test_validator_rules()) return 1;
    if (!test_optimizations()) return 1;
    puts("TTAC lowering, TV-* validator, and 5 local optimization tests passed.");
    return 0;
}
