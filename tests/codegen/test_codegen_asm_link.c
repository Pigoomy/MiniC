/**
 * Minisys-RV 后端代码生成、架构优化、两遍 RISC-V 汇编器（含 RV32C 压缩）与链接器回归测试
 */
#include "parser.h"
#include "type_check.h"
#include "ttac_lower.h"
#include "ttac_validate.h"
#include "ttac_opt.h"
#include "minisys_codegen.h"
#include "minisys_image.h"
#include "assembler.h"
#include "linker.h"
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __func__, __LINE__, #condition); \
    return false; \
} } while (0)

typedef struct BackendFixture {
    AstContext ast;
    PortCatalog ports;
    NameResolutionContext names;
    StaticAnalysisContext analysis;
    TtacContext ttac;
} BackendFixture;

static void bfx_destroy(BackendFixture *fx)
{
    ttac_context_destroy(&fx->ttac);
    static_analysis_context_destroy(&fx->analysis);
    name_resolution_context_destroy(&fx->names);
    port_catalog_destroy(&fx->ports);
    ast_context_destroy(&fx->ast);
}

static char *read_tmp(FILE *stream)
{
    long len;
    char *text;
    if (fflush(stream) != 0 || fseek(stream, 0, SEEK_END) != 0 || (len = ftell(stream)) < 0)
        return NULL;
    text = malloc((size_t)len + 1);
    if (text == NULL) return NULL;
    rewind(stream);
    if (len > 0 && fread(text, 1, (size_t)len, stream) != (size_t)len) {
        free(text);
        return NULL;
    }
    text[len] = '\0';
    return text;
}

static bool bfx_compile(BackendFixture *fx, const char *source, unsigned ttac_opts)
{
    FILE *input = tmpfile();
    MinicParseStatus status;
    TtacValidationResult val;

    memset(fx, 0, sizeof(*fx));
    if (input == NULL) return false;
    if (fwrite(source, 1, strlen(source), input) != strlen(source) || fseek(input, 0, SEEK_SET) != 0) {
        fclose(input);
        return false;
    }
    if (!ast_context_init(&fx->ast, 0) ||
        !port_catalog_init_minisys_rv(&fx->ports) ||
        !port_catalog_add(&fx->ports, "DISP_LOW",  0xFFFFFC00u, 16, true, true) ||
        !port_catalog_add(&fx->ports, "DISP_HIGH", 0xFFFFFC02u, 16, true, true) ||
        !port_catalog_add(&fx->ports, "KEY_DATA",  0xFFFFFC10u, 16, true, false) ||
        !port_catalog_add(&fx->ports, "UART_DATA", 0xFFFFFC40u, 16, true, true) ||
        !port_catalog_add(&fx->ports, "LED_LOW",   0xFFFFFC60u, 16, true, true) ||
        !port_catalog_add(&fx->ports, "SW_LOW",    0xFFFFFC70u, 16, true, false) ||
        !name_resolution_context_init(&fx->names, 0)) {
        fclose(input);
        return false;
    }
    status = minic_parse_stream(&fx->ast, input, "backend_test.mc");
    fclose(input);
    if (status != MINIC_PARSE_OK) return false;
    if (!name_resolution_run(&fx->names, &fx->ast, &fx->ports)) return false;
    if (!static_analysis_context_init(&fx->analysis, &fx->ast, &fx->names,
                                      &fx->ports, PROFILE_STANDARD, 0)) return false;
    if (!static_analysis_run(&fx->analysis)) return false;
    if (!ttac_context_init(&fx->ttac, &fx->ast, &fx->names, &fx->analysis, 0)) return false;
    if (!ttac_lower_translation_unit(&fx->ttac, "minic")) return false;
    if (!ttac_module_validate(&fx->ttac, &val)) return false;
    if (ttac_opts != TTAC_OPT_NONE && !ttac_optimize_module(&fx->ttac, ttac_opts, NULL))
        return false;
    return true;
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

/* ---------- 1. RV32 代码生成与四项架构优化测试 ---------- */
static bool test_rv32_codegen_and_arch_opts(void)
{
    BackendFixture fx;
    MinisysCodegenStats stats_o0, stats_o1;
    FILE *tmp;
    char *asm_o0;
    char *asm_o1;
    char *mach_o1;

    /* 1.1 叶函数帧消去、寄存器直驻、x0 负偏移单指令直访 MMIO、RV32M 乘除与 Load-Use 调度 */
    CHECK(bfx_compile(&fx,
        "int g_arr[4];\n"
        "int add_leaf(int a, int b) { return a + b; }\n"
        "int sum10(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10) {\n"
        "    return a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10;\n"
        "}\n"
        "int compute(int n) {\n"
        "    int x;\n"
        "    int y;\n"
        "    x = g_arr[0];\n"
        "    y = n * 3;\n"
        "    return (x + 5) / 2 + (y % 7);\n"
        "}\n"
        "void interruptServer0(void) { $LED_LOW = $SW_LOW; }\n"
        "void main(void) {\n"
        "    g_arr[0] = sum10(1,2,3,4,5,6,7,8,9,10) + add_leaf(3, 4);\n"
        "    $LED_LOW = compute(6);\n"
        "}\n",
        TTAC_OPT_ALL));

    tmp = tmpfile(); CHECK(tmp != NULL);
    CHECK(minisys_codegen_print_assembly_ex(tmp, fx.ttac.module, MINISYS_DATA_BASE,
                                            MINISYS_BOPT_NONE, &stats_o0));
    asm_o0 = read_tmp(tmp); fclose(tmp); CHECK(asm_o0 != NULL);

    tmp = tmpfile(); CHECK(tmp != NULL);
    CHECK(minisys_codegen_print_assembly_ex(tmp, fx.ttac.module, MINISYS_DATA_BASE,
                                            MINISYS_BOPT_ALL, &stats_o1));
    asm_o1 = read_tmp(tmp); fclose(tmp); CHECK(asm_o1 != NULL);

    tmp = tmpfile(); CHECK(tmp != NULL);
    CHECK(minisys_codegen_print_structured_ex(tmp, fx.ttac.module,
                                              MINISYS_BOPT_ALL, NULL));
    mach_o1 = read_tmp(tmp); fclose(tmp); CHECK(mach_o1 != NULL);

    /* 验证优化效果指标 */
    CHECK(stats_o1.leaf_frames_elided >= 3);
    CHECK(stats_o1.reg_allocated_temps > 0);
    CHECK(stats_o1.dead_locals_elided > 0);
    CHECK(stats_o1.imm_folded_ops > 0);
    CHECK(stats_o1.direct_mmio_ops >= 3);
    CHECK(stats_o1.total_rv_instructions < stats_o0.total_rv_instructions);

    /* 验证 add_leaf 优化为零栈帧（frame=0B leaf=yes save_ra=no） */
    CHECK(strstr(mach_o1, "function @add_leaf: frame=0B leaf=yes save_ra=no") != NULL);
    /* 验证 x0 负偏移单指令直访外设：lhu ..., -912(zero) 与 sh ..., -928(zero) */
    CHECK(strstr(asm_o1, "-912(zero)") != NULL);
    CHECK(strstr(asm_o1, "-928(zero)") != NULL);
    /* 验证 RV32M 硬件 mul / rem 指令 */
    CHECK(strstr(asm_o1, "mul") != NULL && strstr(asm_o1, "rem") != NULL);

    free(asm_o0);
    free(asm_o1);
    free(mach_o1);
    bfx_destroy(&fx);

    /* 1.2 拒绝存在未定义外部 declare func 的独立汇编生成 */
    CHECK(bfx_compile(&fx,
        "int ext_missing(int x);\n"
        "void main(void) { ext_missing(1); }\n",
        TTAC_OPT_ALL));
    tmp = tmpfile(); CHECK(tmp != NULL);
    CHECK(!minisys_codegen_print_assembly_ex(tmp, fx.ttac.module, MINISYS_DATA_BASE,
                                             MINISYS_BOPT_ALL, NULL));
    fclose(tmp);
    bfx_destroy(&fx);

    return true;
}

/* ---------- 2. 两遍 RISC-V 汇编器与 RV32C 16 位压缩测试 ---------- */
static bool test_riscv_assembler_and_rvc(void)
{
    MinisysAssembler asm32, asmc;
    const char *sample_asm =
        "    .text 0x00000000\n"
        "    .globl _start\n"
        "_start:\n"
        "    addi sp, sp, -16\n"
        "    sw   ra, 12(sp)\n"
        "    li   a0, 5\n"
        "    mv   s0, a0\n"
        "    add  s0, s0, a0\n"
        "    sub  s0, s0, s1\n"
        "    mul  a0, s0, a0\n"
        "    div  a1, a0, s0\n"
        "    rem  a2, a0, s0\n"
        "    beqz s0, .Ldone\n"
        "    lw   ra, 12(sp)\n"
        "    addi sp, sp, 16\n"
        ".Ldone:\n"
        "    ret\n"
        "    .data 0x00000100\n"
        "val_word:\n"
        "    .word 0x12345678\n";

    /* 2.1 标准 32 位模式精确位级编码核对 */
    minisys_assembler_init(&asm32, 0, 0x100);
    minisys_assembler_set_rvc(&asm32, false);
    CHECK(minisys_assemble_string(&asm32, sample_asm));
    CHECK(asm32.compressed_inst_count == 0);
    CHECK(asm32.text_size == 13u * 4u);
    CHECK(asm32.data_size == 4u);
    /* addi sp, sp, -16 => 0xFF010113 */
    CHECK(read_u32_le(asm32.text_bytes + 0) == UINT32_C(0xFF010113));
    /* ret (jalr zero, 0(ra)) => 0x00008067 */
    CHECK(read_u32_le(asm32.text_bytes + 12 * 4) == UINT32_C(0x00008067));
    /* .word 0x12345678 小端存储 */
    CHECK(read_u32_le(asm32.data_bytes) == UINT32_C(0x12345678));

    /* 2.2 开启 RV32C 自动压缩：核对代码体积显著缩小及关键 16 位编码 */
    minisys_assembler_init(&asmc, 0, 0x100);
    minisys_assembler_set_rvc(&asmc, true);
    CHECK(minisys_assemble_string(&asmc, sample_asm));
    CHECK(asmc.compressed_inst_count >= 9);
    CHECK(asmc.text_size < asm32.text_size);
    /* 首条指令 c.addi16sp -16: op3=011, bit12=1, rd=2, ci[6:2]=11111, op=01 => 0x717D */
    CHECK(read_u16_le(asmc.text_bytes + 0) == UINT16_C(0x717D));
    /* ret 压缩为 c.jr ra => 0x8082 */
    {
        bool found_c_jr_ra = false;
        size_t off;
        for (off = 0; off + 2 <= asmc.text_size; off += 2) {
            if (read_u16_le(asmc.text_bytes + off) == UINT16_C(0x8082)) {
                found_c_jr_ra = true;
                break;
            }
        }
        CHECK(found_c_jr_ra);
    }
    minisys_assembler_destroy(&asm32);
    minisys_assembler_destroy(&asmc);

    /* 2.3 RVC 分支跨度超出 +-256 字节时的单调不动点松弛测试 */
    {
        const char *relax_asm =
            "    .option rvc\n"
            "    .text\n"
            "start:\n"
            "    beqz s0, far_target\n"
            "    .space 400\n"
            "far_target:\n"
            "    ret\n";
        minisys_assembler_init(&asmc, 0, 0x100);
        CHECK(minisys_assemble_string(&asmc, relax_asm));
        /* beqz s0, +404 已自动从 2B c.beqz 松弛升级为 4B beq，ret 仍压缩为 2B c.jr + 2B 对齐 c.nop */
        CHECK(asmc.full32_inst_count == 1 && asmc.compressed_inst_count == 1);
        minisys_assembler_destroy(&asmc);
    }

    /* 2.4 非法汇编负例诊断测试 */
    {
        minisys_assembler_init(&asm32, 0, 0x100);
        CHECK(!minisys_assemble_string(&asm32, "    .text\n    j missing_label\n"));
        minisys_assembler_destroy(&asm32);

        minisys_assembler_init(&asm32, 0, 0x100);
        CHECK(!minisys_assemble_string(&asm32, "    .text\ndup:\ndup:\n    nop\n"));
        minisys_assembler_destroy(&asm32);

        minisys_assembler_init(&asm32, 0, 0x100);
        CHECK(!minisys_assemble_string(&asm32, "    .text\n    addi a0, a0, 4096\n"));
        minisys_assembler_destroy(&asm32);
    }

    return true;
}

/* ---------- 3. 链接器、系统映像（.coe / .bin）与端到端全链路测试 ---------- */
static bool test_linker_and_system_image(void)
{
    BackendFixture fx;
    MinisysMemoryMap map = minisys_memory_map_default();
    const char *prgm_coe = "build/test_prgmip32.coe";
    const char *dmem_coe = "build/test_dmem32.coe";
    const char *imem_bin = "build/test_imem.bin";
    const char *dmem_bin = "build/test_dmem.bin";
    size_t prgm_sz = 0, bin_sz = 0;
    uint8_t *prgm_txt = NULL, *bin_bytes = NULL;

    CHECK(bfx_compile(&fx,
        "int counter;\n"
        "short table[4];\n"
        "int fib(int n) {\n"
        "    if (n <= 1) return n;\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "void interruptServer0(void) {\n"
        "    ++counter;\n"
        "    $LED_LOW = counter;\n"
        "}\n"
        "void interruptServer1(void) {\n"
        "    $LED_LOW = $SW_LOW;\n"
        "}\n"
        "void main(void) {\n"
        "    table[0] = fib(7);\n"
        "    $LED_LOW = table[0];\n"
        "}\n",
        TTAC_OPT_ALL));

    CHECK(minisys_emit_image_ex(fx.ttac.module, &map, MINISYS_BOPT_ALL,
                                prgm_coe, dmem_coe, imem_bin, dmem_bin));

    prgm_txt = linker_read_file(prgm_coe, &prgm_sz);
    bin_bytes = linker_read_file(imem_bin, &bin_sz);
    CHECK(prgm_txt != NULL && bin_bytes != NULL);
    CHECK(strstr((const char *)prgm_txt, "memory_initialization_radix=16;") != NULL);
    /* _trap_entry 位于 0x0100，且正式 BIOS 包含 POST 自检与中断使能，因此 IMEM 长度必大于 0x0180 且 4B 对齐 */
    CHECK(bin_sz > 0x0180u && (bin_sz % 4u) == 0u && bin_sz <= MINISYS_IMEM_BYTES);

    /* 校验生成的系统汇编中已包含正式 BIOS 的 POST 自检、全局区清零与 mie/mstatus 中断使能 */
    {
        FILE *sys_tmp = tmpfile();
        char *sys_txt;
        CHECK(sys_tmp != NULL);
        CHECK(minisys_codegen_print_system_assembly_ex(sys_tmp, fx.ttac.module, &map,
                                                       MINISYS_BOPT_ALL, NULL));
        sys_txt = read_tmp(sys_tmp);
        fclose(sys_tmp);
        CHECK(sys_txt != NULL);
        CHECK(strstr(sys_txt, "_bios_boot:") != NULL);
        CHECK(strstr(sys_txt, "_post_pass:") != NULL);
        CHECK(strstr(sys_txt, "_bios_zero_data:") != NULL);
        CHECK(strstr(sys_txt, "csrrsi zero, mstatus, 8") != NULL);
        CHECK(strstr(sys_txt, "0x00000880") != NULL);
        free(sys_txt);
    }

    free(prgm_txt);
    free(bin_bytes);
    (void)remove(prgm_coe);
    (void)remove(dmem_coe);
    (void)remove(imem_bin);
    (void)remove(dmem_bin);
    bfx_destroy(&fx);

    /* 3.2 超过 64 KiB DMEM 栈保护上界的全局大数组必须在映像生成阶段被安全拦截 */
    CHECK(bfx_compile(&fx,
        "int too_huge[16384];\n"
        "void main(void) { too_huge[0] = 1; }\n",
        TTAC_OPT_ALL));
    CHECK(!minisys_emit_image_ex(fx.ttac.module, &map, MINISYS_BOPT_ALL,
                                 prgm_coe, dmem_coe, NULL, NULL));
    bfx_destroy(&fx);

    return true;
}

/* ---------- 4. 轻量级 RV32IMC 指令集解释执行器（ISS）与 -O0 vs --opt 差分测试 ---------- */
typedef struct Rv32Iss {
    uint32_t x[32];
    uint32_t pc;
    uint32_t mstatus, mie, mtvec, mepc, mcause, mtval, mscratch;
    uint8_t  imem[MINISYS_IMEM_BYTES];
    uint8_t  dmem[MINISYS_DMEM_BYTES];
    uint16_t mmio[72];       /* 0xFFFFFC00 .. 0xFFFFFC8F (72 halfwords) */
    uint32_t mmio_reads[72];
    uint32_t mmio_writes[72];
    uint16_t out_trace[128]; /* 按序记录对 LED_LOW / DISP_LOW 的每次写入值 */
    size_t   out_trace_len;
    size_t   steps;
} Rv32Iss;

static uint32_t sext_u32(uint32_t val, unsigned bits)
{
    uint32_t mask = (UINT32_C(1) << bits) - 1u;
    uint32_t sign = UINT32_C(1) << (bits - 1u);
    val &= mask;
    return (val ^ sign) - sign;
}

static uint32_t sra_u32(uint32_t val, unsigned shamt)
{
    shamt &= 31u;
    if (shamt == 0u) return val;
    return (val >> shamt) |
           ((val & UINT32_C(0x80000000)) != 0u ? (~UINT32_C(0) << (32u - shamt)) : 0u);
}

static uint32_t pack_i(uint32_t op, uint32_t rd, uint32_t f3, uint32_t rs1, uint32_t imm)
{
    return ((imm & 0xFFFu) << 20) | ((rs1 & 0x1Fu) << 15) |
           ((f3 & 0x7u) << 12) | ((rd & 0x1Fu) << 7) | (op & 0x7Fu);
}

static uint32_t pack_r(uint32_t f7, uint32_t rd, uint32_t f3, uint32_t rs1, uint32_t rs2)
{
    return ((f7 & 0x7Fu) << 25) | ((rs2 & 0x1Fu) << 20) | ((rs1 & 0x1Fu) << 15) |
           ((f3 & 0x7u) << 12) | ((rd & 0x1Fu) << 7) | 0x33u;
}

static uint32_t pack_s(uint32_t rs1, uint32_t rs2, uint32_t imm)
{
    return (((imm >> 5) & 0x7Fu) << 25) | ((rs2 & 0x1Fu) << 20) | ((rs1 & 0x1Fu) << 15) |
           (2u << 12) | ((imm & 0x1Fu) << 7) | 0x23u;
}

static uint32_t pack_b(uint32_t rs1, uint32_t ne, uint32_t imm)
{
    return (((imm >> 12) & 1u) << 31) | (((imm >> 5) & 0x3Fu) << 25) |
           ((rs1 & 0x1Fu) << 15) | ((ne & 1u) << 12) |
           (((imm >> 1) & 0xFu) << 8) | (((imm >> 11) & 1u) << 7) | 0x63u;
}

static uint32_t pack_j(uint32_t rd, uint32_t imm)
{
    return (((imm >> 20) & 1u) << 31) | (((imm >> 1) & 0x3FFu) << 21) |
           (((imm >> 11) & 1u) << 20) | (((imm >> 12) & 0xFFu) << 12) |
           ((rd & 0x1Fu) << 7) | 0x6Fu;
}

/* 与硬件 rv_decompress.sv 位级完全一致的 RV32C 16 位展开器 */
static bool iss_expand_rvc(uint16_t ci, uint32_t *inst_out)
{
    uint32_t rd  = (ci >> 7) & 0x1Fu;
    uint32_t rp1 = 8u + ((ci >> 7) & 0x7u);
    uint32_t rp2 = 8u + ((ci >> 2) & 0x7u);
    uint32_t f3  = (ci >> 13) & 0x7u;
    uint32_t imm = 0;

    switch (ci & 0x3u) {
    case 0:
        switch (f3) {
        case 0: /* C.ADDI4SPN */
            imm = (((ci >> 7) & 0xFu) << 6) | (((ci >> 11) & 0x3u) << 4) |
                  (((ci >> 5) & 1u) << 3) | (((ci >> 6) & 1u) << 2);
            if (imm == 0u) return false;
            *inst_out = pack_i(0x13u, rp2, 0, 2u, imm);
            return true;
        case 2: /* C.LW */
            imm = (((ci >> 5) & 1u) << 6) | (((ci >> 10) & 0x7u) << 3) | (((ci >> 6) & 1u) << 2);
            *inst_out = pack_i(0x03u, rp2, 2u, rp1, imm);
            return true;
        case 6: /* C.SW */
            imm = (((ci >> 5) & 1u) << 6) | (((ci >> 10) & 0x7u) << 3) | (((ci >> 6) & 1u) << 2);
            *inst_out = pack_s(rp1, rp2, imm);
            return true;
        default:
            return false;
        }
    case 1:
        switch (f3) {
        case 0: /* C.ADDI / C.NOP */
            imm = sext_u32((((ci >> 12) & 1u) << 5) | ((ci >> 2) & 0x1Fu), 6);
            *inst_out = pack_i(0x13u, rd, 0, rd, imm);
            return true;
        case 1: case 5: /* C.JAL / C.J */
            imm = sext_u32((((ci >> 12) & 1u) << 11) | (((ci >> 8) & 1u) << 10) |
                           (((ci >> 9) & 0x3u) << 8) | (((ci >> 6) & 1u) << 7) |
                           (((ci >> 7) & 1u) << 6)   | (((ci >> 2) & 1u) << 5) |
                           (((ci >> 11) & 1u) << 4)  | (((ci >> 3) & 0x7u) << 1), 12);
            *inst_out = pack_j(f3 == 1u ? 1u : 0u, imm);
            return true;
        case 2: /* C.LI */
            imm = sext_u32((((ci >> 12) & 1u) << 5) | ((ci >> 2) & 0x1Fu), 6);
            *inst_out = pack_i(0x13u, rd, 0, 0, imm);
            return true;
        case 3: /* C.ADDI16SP / C.LUI */
            if (rd == 2u) {
                imm = sext_u32((((ci >> 12) & 1u) << 9) | (((ci >> 3) & 0x3u) << 7) |
                               (((ci >> 5) & 1u) << 6)  | (((ci >> 2) & 1u) << 5) |
                               (((ci >> 6) & 1u) << 4), 10);
                if (imm == 0u) return false;
                *inst_out = pack_i(0x13u, 2u, 0, 2u, imm);
                return true;
            }
            imm = sext_u32((((ci >> 12) & 1u) << 17) | (((ci >> 2) & 0x1Fu) << 12), 18);
            if (imm == 0u) return false;
            *inst_out = (imm & UINT32_C(0xFFFFF000)) | (rd << 7) | 0x37u;
            return true;
        case 4:
            switch ((ci >> 10) & 0x3u) {
            case 0: case 1: /* C.SRLI / C.SRAI */
                if (((ci >> 12) & 1u) != 0u) return false;
                imm = ((ci >> 2) & 0x1Fu) | ((((ci >> 10) & 1u) != 0u) ? 0x400u : 0u);
                *inst_out = pack_i(0x13u, rp1, 5u, rp1, imm);
                return true;
            case 2: /* C.ANDI */
                imm = sext_u32((((ci >> 12) & 1u) << 5) | ((ci >> 2) & 0x1Fu), 6);
                *inst_out = pack_i(0x13u, rp1, 7u, rp1, imm);
                return true;
            case 3:
                if (((ci >> 12) & 1u) != 0u) return false;
                switch ((ci >> 5) & 0x3u) {
                case 0: *inst_out = pack_r(0x20u, rp1, 0, rp1, rp2); return true;
                case 1: *inst_out = pack_r(0x00u, rp1, 4u, rp1, rp2); return true;
                case 2: *inst_out = pack_r(0x00u, rp1, 6u, rp1, rp2); return true;
                case 3: *inst_out = pack_r(0x00u, rp1, 7u, rp1, rp2); return true;
                }
                return false;
            }
            return false;
        case 6: case 7: /* C.BEQZ / C.BNEZ */
            imm = sext_u32((((ci >> 12) & 1u) << 8) | (((ci >> 5) & 0x3u) << 6) |
                           (((ci >> 2) & 1u) << 5)  | (((ci >> 10) & 0x3u) << 3) |
                           (((ci >> 3) & 0x3u) << 1), 9);
            *inst_out = pack_b(rp1, f3 & 1u, imm);
            return true;
        default:
            return false;
        }
    case 2:
        switch (f3) {
        case 0: /* C.SLLI */
            if (((ci >> 12) & 1u) != 0u) return false;
            *inst_out = pack_i(0x13u, rd, 1u, rd, (ci >> 2) & 0x1Fu);
            return true;
        case 2: /* C.LWSP */
            if (rd == 0u) return false;
            imm = (((ci >> 2) & 0x3u) << 6) | (((ci >> 12) & 1u) << 5) | (((ci >> 4) & 0x7u) << 2);
            *inst_out = pack_i(0x03u, rd, 2u, 2u, imm);
            return true;
        case 4:
            if (((ci >> 12) & 1u) == 0u) {
                if (((ci >> 2) & 0x1Fu) == 0u) {
                    if (rd == 0u) return false;
                    *inst_out = pack_i(0x67u, 0, 0, rd, 0); /* C.JR */
                } else {
                    *inst_out = pack_r(0, rd, 0, 0, (ci >> 2) & 0x1Fu); /* C.MV */
                }
                return true;
            }
            if (((ci >> 2) & 0x1Fu) == 0u) {
                *inst_out = (rd == 0u) ? UINT32_C(0x00100073) : pack_i(0x67u, 1u, 0, rd, 0);
            } else {
                *inst_out = pack_r(0, rd, 0, rd, (ci >> 2) & 0x1Fu); /* C.ADD */
            }
            return true;
        case 6: /* C.SWSP */
            imm = (((ci >> 7) & 0x3u) << 6) | (((ci >> 9) & 0xFu) << 2);
            *inst_out = pack_s(2u, (ci >> 2) & 0x1Fu, imm);
            return true;
        default:
            return false;
        }
    default:
        return false;
    }
}

static bool iss_mem_load(Rv32Iss *s, uint32_t addr, unsigned size, bool is_unsigned, uint32_t *out)
{
    if ((size == 2u && (addr & 1u) != 0u) || (size == 4u && (addr & 3u) != 0u)) return false;
    if ((uint64_t)addr + size <= MINISYS_DMEM_BYTES) {
        uint32_t v = 0;
        if (size == 1u) v = s->dmem[addr];
        else if (size == 2u) v = read_u16_le(s->dmem + addr);
        else v = read_u32_le(s->dmem + addr);
        if (!is_unsigned && size == 1u) v = sext_u32(v, 8);
        if (!is_unsigned && size == 2u) v = sext_u32(v, 16);
        *out = v;
        return true;
    }
    if (addr >= UINT32_C(0xFFFFFC00) && (uint64_t)addr + size <= UINT32_C(0xFFFFFC90)) {
        size_t idx = (addr - UINT32_C(0xFFFFFC00)) >> 1;
        uint32_t v;
        s->mmio_reads[idx]++;
        if (size == 2u) {
            v = s->mmio[idx];
            *out = is_unsigned ? v : sext_u32(v, 16);
            return true;
        }
        if (size == 4u) {
            s->mmio_reads[idx + 1]++;
            *out = (uint32_t)s->mmio[idx] | ((uint32_t)s->mmio[idx + 1] << 16);
            return true;
        }
    }
    return false;
}

static bool iss_mem_store(Rv32Iss *s, uint32_t addr, unsigned size, uint32_t val)
{
    if ((size == 2u && (addr & 1u) != 0u) || (size == 4u && (addr & 3u) != 0u)) return false;
    if ((uint64_t)addr + size <= MINISYS_DMEM_BYTES) {
        if (size == 1u) {
            s->dmem[addr] = (uint8_t)(val & 0xFFu);
        } else if (size == 2u) {
            s->dmem[addr]     = (uint8_t)(val & 0xFFu);
            s->dmem[addr + 1] = (uint8_t)((val >> 8) & 0xFFu);
        } else {
            s->dmem[addr]     = (uint8_t)(val & 0xFFu);
            s->dmem[addr + 1] = (uint8_t)((val >> 8) & 0xFFu);
            s->dmem[addr + 2] = (uint8_t)((val >> 16) & 0xFFu);
            s->dmem[addr + 3] = (uint8_t)((val >> 24) & 0xFFu);
        }
        return true;
    }
    if (addr >= UINT32_C(0xFFFFFC00) && (uint64_t)addr + size <= UINT32_C(0xFFFFFC90)) {
        size_t idx = (addr - UINT32_C(0xFFFFFC00)) >> 1;
        if (size == 1u) return false; /* 严格对齐硬件：MMIO 禁止单字节写 sb */
        s->mmio_writes[idx]++;
        /* UART_DATA (0xFC40) 写入走 TX 通道，不覆盖预置的 RX 缓冲读值 0x005A */
        if (addr != UINT32_C(0xFFFFFC40)) {
            s->mmio[idx] = (uint16_t)(val & 0xFFFFu);
        }
        if (size == 4u) {
            s->mmio_writes[idx + 1]++;
            s->mmio[idx + 1] = (uint16_t)((val >> 16) & 0xFFFFu);
        }
        if ((addr == UINT32_C(0xFFFFFC60) || addr == UINT32_C(0xFFFFFC00)) &&
            s->out_trace_len < sizeof(s->out_trace) / sizeof(s->out_trace[0])) {
            s->out_trace[s->out_trace_len++] = (uint16_t)(val & 0xFFFFu);
        }
        return true;
    }
    return false;
}

static uint32_t *iss_csr_ptr(Rv32Iss *s, uint32_t csr)
{
    switch (csr) {
    case 0x300u: return &s->mstatus;
    case 0x304u: return &s->mie;
    case 0x305u: return &s->mtvec;
    case 0x340u: return &s->mscratch;
    case 0x341u: return &s->mepc;
    case 0x342u: return &s->mcause;
    case 0x343u: return &s->mtval;
    default:     return NULL;
    }
}

static bool iss_run_system(Rv32Iss *s, const uint8_t *imem_img, size_t imem_sz,
                           const uint8_t *data_img, size_t data_sz,
                           uint32_t data_base, size_t max_steps)
{
    memset(s, 0, sizeof(*s));
    if (imem_sz > MINISYS_IMEM_BYTES || (uint64_t)data_base + data_sz > MINISYS_DMEM_BYTES)
        return false;
    if (imem_sz > 0) memcpy(s->imem, imem_img, imem_sz);
    if (data_sz > 0) memcpy(s->dmem + data_base, data_img, data_sz);

    /* 硬件外设复位初值：UART TX_READY=1，UART_DATA RX 预置非零 0x005A 以精准捕捉 t0 污染 */
    s->mmio[(0xFFFFFC04u - 0xFFFFFC00u) >> 1] = 0xFF00u;
    s->mmio[(0xFFFFFC10u - 0xFFFFFC00u) >> 1] = 0x000Cu;
    s->mmio[(0xFFFFFC40u - 0xFFFFFC00u) >> 1] = 0x005Au;
    s->mmio[(0xFFFFFC42u - 0xFFFFFC00u) >> 1] = 0x0002u;
    s->mmio[(0xFFFFFC70u - 0xFFFFFC00u) >> 1] = 0x1234u;
    s->mmio[(0xFFFFFC84u - 0xFFFFFC00u) >> 1] = 0x001Cu;
    s->mtvec = MINISYS_TRAP_VECTOR;

    for (s->steps = 0; s->steps < max_steps; s->steps++) {
        uint16_t lo16;
        uint32_t inst = 0;
        uint32_t step_len = 4u;
        uint32_t next_pc;
        uint32_t op, rd, f3, rs1, rs2, f7;

        if ((s->pc & 1u) != 0u || s->pc + 2u > MINISYS_IMEM_BYTES) return false;
        lo16 = read_u16_le(s->imem + s->pc);
        if ((lo16 & 0x3u) != 0x3u) {
            if (!iss_expand_rvc(lo16, &inst)) return false;
            step_len = 2u;
        } else {
            if (s->pc + 4u > MINISYS_IMEM_BYTES) return false;
            inst = (uint32_t)lo16 | ((uint32_t)read_u16_le(s->imem + s->pc + 2u) << 16);
        }

        next_pc = s->pc + step_len;
        op  = inst & 0x7Fu;
        rd  = (inst >> 7) & 0x1Fu;
        f3  = (inst >> 12) & 0x7u;
        rs1 = (inst >> 15) & 0x1Fu;
        rs2 = (inst >> 20) & 0x1Fu;
        f7  = (inst >> 25) & 0x7Fu;

        switch (op) {
        case 0x37u: /* LUI */
            if (rd != 0u) s->x[rd] = inst & UINT32_C(0xFFFFF000);
            break;
        case 0x17u: /* AUIPC */
            if (rd != 0u) s->x[rd] = s->pc + (inst & UINT32_C(0xFFFFF000));
            break;
        case 0x6Fu: { /* JAL */
            uint32_t imm = sext_u32((((inst >> 31) & 1u) << 20) |
                                    (((inst >> 12) & 0xFFu) << 12) |
                                    (((inst >> 20) & 1u) << 11) |
                                    (((inst >> 21) & 0x3FFu) << 1), 21);
            next_pc = s->pc + imm;
            if (rd != 0u) s->x[rd] = s->pc + step_len;
            if (next_pc == s->pc) {
                /* 命中自旋停机（_halt_spin）：验证 BIOS POST 通过且无同步异常 */
                s->x[0] = 0;
                return read_u32_le(s->dmem + 0) == UINT32_C(0x42494F53) &&
                       read_u32_le(s->dmem + 28) == 1u;
            }
            break;
        }
        case 0x67u: { /* JALR */
            uint32_t imm = sext_u32(inst >> 20, 12);
            uint32_t tgt = (s->x[rs1] + imm) & ~UINT32_C(1);
            if (rd != 0u) s->x[rd] = s->pc + step_len;
            next_pc = tgt;
            break;
        }
        case 0x63u: { /* BRANCH */
            uint32_t imm = sext_u32((((inst >> 31) & 1u) << 12) |
                                    (((inst >> 7) & 1u) << 11) |
                                    (((inst >> 25) & 0x3Fu) << 5) |
                                    (((inst >> 8) & 0xFu) << 1), 13);
            uint32_t a = s->x[rs1], b = s->x[rs2];
            bool take = false;
            switch (f3) {
            case 0u: take = (a == b); break;
            case 1u: take = (a != b); break;
            case 4u: take = ((int32_t)a < (int32_t)b); break;
            case 5u: take = ((int32_t)a >= (int32_t)b); break;
            case 6u: take = (a < b); break;
            case 7u: take = (a >= b); break;
            default: return false;
            }
            if (take) next_pc = s->pc + imm;
            break;
        }
        case 0x03u: { /* LOAD */
            uint32_t imm = sext_u32(inst >> 20, 12);
            uint32_t val = 0;
            unsigned sz = (f3 & 3u) == 0u ? 1u : ((f3 & 3u) == 1u ? 2u : 4u);
            if ((f3 & 3u) == 3u || !iss_mem_load(s, s->x[rs1] + imm, sz, (f3 & 4u) != 0u, &val))
                return false;
            if (rd != 0u) s->x[rd] = val;
            break;
        }
        case 0x23u: { /* STORE */
            uint32_t imm = sext_u32(((inst >> 25) << 5) | ((inst >> 7) & 0x1Fu), 12);
            unsigned sz = f3 == 0u ? 1u : (f3 == 1u ? 2u : 4u);
            if (f3 > 2u || !iss_mem_store(s, s->x[rs1] + imm, sz, s->x[rs2]))
                return false;
            break;
        }
        case 0x13u: { /* OP-IMM */
            uint32_t imm = sext_u32(inst >> 20, 12);
            uint32_t a = s->x[rs1], res = 0;
            switch (f3) {
            case 0u: res = a + imm; break;
            case 2u: res = ((int32_t)a < (int32_t)imm) ? 1u : 0u; break;
            case 3u: res = (a < imm) ? 1u : 0u; break;
            case 4u: res = a ^ imm; break;
            case 6u: res = a | imm; break;
            case 7u: res = a & imm; break;
            case 1u: if (f7 != 0u) return false; res = a << (rs2 & 31u); break;
            case 5u:
                if (f7 == 0u) res = a >> (rs2 & 31u);
                else if (f7 == 0x20u) res = sra_u32(a, rs2 & 31u);
                else return false;
                break;
            }
            if (rd != 0u) s->x[rd] = res;
            break;
        }
        case 0x33u: { /* OP & RV32M */
            uint32_t a = s->x[rs1], b = s->x[rs2], res = 0;
            if (f7 == 0x01u) {
                switch (f3) {
                case 0u: res = a * b; break;
                case 1u: res = (uint32_t)(((uint64_t)((int64_t)(int32_t)a * (int64_t)(int32_t)b)) >> 32); break;
                case 2u: res = (uint32_t)(((uint64_t)((int64_t)(int32_t)a * (int64_t)(uint64_t)b)) >> 32); break;
                case 3u: res = (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32); break;
                case 4u:
                    if (b == 0u) res = UINT32_C(0xFFFFFFFF);
                    else if (a == UINT32_C(0x80000000) && b == UINT32_C(0xFFFFFFFF)) res = a;
                    else res = (uint32_t)((int32_t)a / (int32_t)b);
                    break;
                case 5u: res = (b == 0u) ? UINT32_C(0xFFFFFFFF) : (a / b); break;
                case 6u:
                    if (b == 0u) res = a;
                    else if (a == UINT32_C(0x80000000) && b == UINT32_C(0xFFFFFFFF)) res = 0u;
                    else res = (uint32_t)((int32_t)a % (int32_t)b);
                    break;
                case 7u: res = (b == 0u) ? a : (a % b); break;
                }
            } else {
                switch (f3) {
                case 0u: res = (f7 == 0x20u) ? (a - b) : (a + b); break;
                case 1u: res = a << (b & 31u); break;
                case 2u: res = ((int32_t)a < (int32_t)b) ? 1u : 0u; break;
                case 3u: res = (a < b) ? 1u : 0u; break;
                case 4u: res = a ^ b; break;
                case 5u: res = (f7 == 0x20u) ? sra_u32(a, b & 31u) : (a >> (b & 31u)); break;
                case 6u: res = a | b; break;
                case 7u: res = a & b; break;
                }
            }
            if (rd != 0u) s->x[rd] = res;
            break;
        }
        case 0x0Fu: /* FENCE / FENCE.I */
            break;
        case 0x73u: { /* SYSTEM / Zicsr */
            if (f3 == 0u) {
                if (inst == UINT32_C(0x30200073)) { next_pc = s->mepc; break; }
                if (inst == UINT32_C(0x10500073)) break;
                return false;
            }
            {
                uint32_t csr_addr = inst >> 20;
                uint32_t *cptr = iss_csr_ptr(s, csr_addr);
                uint32_t old_v = (cptr != NULL) ? *cptr : 0u;
                uint32_t src_v = (f3 & 4u) != 0u ? rs1 : s->x[rs1];
                uint32_t new_v = old_v;
                if ((f3 & 3u) == 1u) new_v = src_v;
                else if ((f3 & 3u) == 2u) new_v = old_v | src_v;
                else if ((f3 & 3u) == 3u) new_v = old_v & ~src_v;
                if (cptr != NULL) *cptr = new_v;
                if (rd != 0u) s->x[rd] = old_v;
            }
            break;
        }
        default:
            return false;
        }
        s->x[0] = 0;
        s->pc = next_pc;
    }
    return false;
}

static bool compile_and_run_iss(const char *source, unsigned ttac_opts,
                                unsigned backend_opts, Rv32Iss *iss_out,
                                MinisysCodegenStats *bstats_out)
{
    BackendFixture fx;
    MinisysMemoryMap map = minisys_memory_map_default();
    MinisysAssembler as;
    FILE *sys_tmp = NULL;
    char *sys_asm = NULL;
    bool ok = false;

    if (!bfx_compile(&fx, source, ttac_opts)) return false;
    sys_tmp = tmpfile();
    if (sys_tmp == NULL) { bfx_destroy(&fx); return false; }

    if (!minisys_codegen_print_system_assembly_ex(sys_tmp, fx.ttac.module, &map,
                                                  backend_opts, bstats_out)) {
        fclose(sys_tmp);
        bfx_destroy(&fx);
        return false;
    }
    sys_asm = read_tmp(sys_tmp);
    fclose(sys_tmp);
    if (sys_asm == NULL) { bfx_destroy(&fx); return false; }

    minisys_assembler_init(&as, map.text_base, map.data_base);
    minisys_assembler_set_rvc(&as, (backend_opts & MINISYS_BOPT_RVC) != 0);
    if (minisys_assemble_string(&as, sys_asm)) {
        ok = iss_run_system(iss_out, as.text_bytes, as.text_size,
                            as.data_bytes, as.data_size, map.data_base, 200000u);
    }
    minisys_assembler_destroy(&as);
    free(sys_asm);
    bfx_destroy(&fx);
    return ok;
}

static bool assert_diff_o0_vs_opt(const char *source, Rv32Iss *o0_out,
                                  Rv32Iss *opt_out, MinisysCodegenStats *opt_stats_out)
{
    Rv32Iss *s0 = calloc(1, sizeof(*s0));
    Rv32Iss *s1 = calloc(1, sizeof(*s1));
    bool ok = false;
    if (s0 == NULL || s1 == NULL) { free(s0); free(s1); return false; }

    if (compile_and_run_iss(source, TTAC_OPT_NONE, MINISYS_BOPT_NONE, s0, NULL) &&
        compile_and_run_iss(source, TTAC_OPT_ALL, MINISYS_BOPT_ALL, s1, opt_stats_out)) {
        size_t uart_idx = (0xFFFFFC40u - 0xFFFFFC00u) >> 1;
        size_t key_idx  = (0xFFFFFC10u - 0xFFFFFC00u) >> 1;
        size_t led_idx  = (0xFFFFFC60u - 0xFFFFFC00u) >> 1;
        size_t disp_idx = (0xFFFFFC00u - 0xFFFFFC00u) >> 1;
        ok = (s0->out_trace_len == s1->out_trace_len) &&
             (memcmp(s0->out_trace, s1->out_trace,
                     s0->out_trace_len * sizeof(uint16_t)) == 0) &&
             (s0->mmio[led_idx] == s1->mmio[led_idx]) &&
             (s0->mmio[disp_idx] == s1->mmio[disp_idx]) &&
             (s0->mmio_reads[uart_idx] == s1->mmio_reads[uart_idx]) &&
             (s0->mmio_reads[key_idx] == s1->mmio_reads[key_idx]) &&
             (memcmp(s0->dmem + MINISYS_DATA_BASE, s1->dmem + MINISYS_DATA_BASE, 512u) == 0);
    }

    if (ok && o0_out != NULL) *o0_out = *s0;
    if (ok && opt_out != NULL) *opt_out = *s1;
    free(s0);
    free(s1);
    return ok;
}

static bool test_execution_differential_and_bios(void)
{
    Rv32Iss *s_o0  = calloc(1, sizeof(*s_o0));
    Rv32Iss *s_opt = calloc(1, sizeof(*s_opt));
    MinisysCodegenStats stats;
    CHECK(s_o0 != NULL && s_opt != NULL);

    /* 4.1 回归测试 Bug 1：栈帧 > 2 KiB（局部大数组 + 高偏移栈溢出下标 + 全局数组复合寻址） */
    CHECK(assert_diff_o0_vs_opt(
        "int g_cs[8];\n"
        "int heavy_frame_index(int seed) {\n"
        "    int big_local[600];\n"
        "    int v0; int v1; int v2; int v3; int v4; int v5; int v6; int v7;\n"
        "    int v8; int v9; int v10; int v11; int v12; int v13; int v14; int v15;\n"
        "    int idx_a; int idx_b;\n"
        "    v0 = seed + 1; v1 = v0 + 1; v2 = v1 + 1; v3 = v2 + 1;\n"
        "    v4 = v3 + 1;   v5 = v4 + 1; v6 = v5 + 1; v7 = v6 + 1;\n"
        "    v8 = v7 + 1;   v9 = v8 + 1; v10 = v9 + 1; v11 = v10 + 1;\n"
        "    v12 = v11 + 1; v13 = v12 + 1; v14 = v13 + 1; v15 = v14 + 1;\n"
        "    idx_a = (v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 +\n"
        "             v8 + v9 + v10 + v11 + v12 + v13 + v14 + v15 + 5) & 7;\n"
        "    idx_b = idx_a + 550;\n"
        "    g_cs[idx_a] = 1357;\n"
        "    big_local[idx_b] = 2468;\n"
        "    return g_cs[idx_a] + big_local[idx_b] + idx_a;\n"
        "}\n"
        "void main(void) {\n"
        "    $DISP_LOW = heavy_frame_index(3);\n"
        "}\n",
        s_o0, s_opt, &stats));
    /* sum(4..19) = 184; (184 + 5) & 7 = 5 => 1357 + 2468 + 5 = 3830 */
    CHECK(s_opt->mmio[(0xFFFFFC00u - 0xFFFFFC00u) >> 1] == 3830u);

    /* 4.2 回归测试 Bug 2：丢弃返回值的 $UART_DATA; / $KEY_DATA; 外设读跨越活跃 t0 临时变量 */
    CHECK(assert_diff_o0_vs_opt(
        "int poll_clear_hazard(int b) {\n"
        "    int a;\n"
        "    a = b - 100;\n"
        "    $UART_DATA;\n"
        "    $KEY_DATA;\n"
        "    return a;\n"
        "}\n"
        "void main(void) {\n"
        "    $LED_LOW = poll_clear_hazard(41);\n"
        "}\n",
        s_o0, s_opt, &stats));
    /* 41 - 100 = -59 => 16 位补码 0xFFC5 (65477)，绝不能被 UART_DATA 的 0x005A 覆盖！ */
    CHECK(s_opt->mmio[(0xFFFFFC60u - 0xFFFFFC00u) >> 1] == (uint16_t)(-59));
    /* BIOS 启动净化各读了 1 次 UART_DATA/KEY_DATA，加上用户代码各读 1 次，共 2 次 */
    CHECK(s_opt->mmio_reads[(0xFFFFFC40u - 0xFFFFFC00u) >> 1] == 2u);
    CHECK(s_opt->mmio_reads[(0xFFFFFC10u - 0xFFFFFC00u) >> 1] == 2u);

    /* 4.3 递归 fact（验证只读形参槽跨块提升与栈槽消去）、fib、多轮链式折叠、谓词取反分支与窄类型扩展 */
    CHECK(assert_diff_o0_vs_opt(
        "int fact(int n) {\n"
        "    if (n <= 1) return 1;\n"
        "    return n * fact(n - 1);\n"
        "}\n"
        "short narrow_mix(char c, short h) {\n"
        "    int k;\n"
        "    k = (2 + 3) * 4;\n"
        "    return c + h + k;\n"
        "}\n"
        "void main(void) {\n"
        "    int acc;\n"
        "    int i;\n"
        "    acc = 0;\n"
        "    i = 1;\n"
        "    while (i <= 6) {\n"
        "        if ((i & 1) == 0) acc = acc + i;\n"
        "        else acc = acc + i * 2;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    $DISP_LOW = fact(7);\n"
        "    $LED_LOW = acc + narrow_mix(-5, 100);\n"
        "}\n",
        s_o0, s_opt, &stats));
    /* fact(7) = 5040；acc = 2+6+2+10+4+14? i=1:2, 2:2, 3:6, 4:4, 5:10, 6:6 => acc=30; -5+100+20=115 => 145 */
    CHECK(s_opt->mmio[(0xFFFFFC00u - 0xFFFFFC00u) >> 1] == 5040u);
    CHECK(s_opt->mmio[(0xFFFFFC60u - 0xFFFFFC00u) >> 1] == 145u);
    CHECK(s_opt->steps < s_o0->steps);
    CHECK(stats.dead_locals_elided >= 4);

    /* 4.4 窄类型（char/short）负常量 ABI 32 位有符号扩展契约与栈传窄负常量回归测试 */
    {
        BackendFixture fx;
        FILE *tmp;
        char *asm_txt;
        const char *narrow_src =
            "char id_c(char c) { return c; }\n"
            "short id_s(short s) { return s; }\n"
            "int mix10_narrow(int a0, int a1, int a2, int a3, int a4,\n"
            "                 int a5, int a6, int a7, char c8, short s9) {\n"
            "    return a0 + a7 + c8 + s9;\n"
            "}\n"
            "void main(void) {\n"
            "    $LED_LOW = id_c(-5) + id_s(-500) + mix10_narrow(1,2,3,4,5,6,7,8, -7, -300);\n"
            "}\n";
        CHECK(bfx_compile(&fx, narrow_src, TTAC_OPT_ALL));
        tmp = tmpfile(); CHECK(tmp != NULL);
        CHECK(minisys_codegen_print_assembly_ex(tmp, fx.ttac.module, MINISYS_DATA_BASE,
                                                MINISYS_BOPT_ALL, NULL));
        asm_txt = read_tmp(tmp); fclose(tmp); CHECK(asm_txt != NULL);
        /* 调用点必须发射有符号扩展 32 位常量 -5 / -500 / -7 / -300，绝不能发射无符号掩码 251 / 65036 */
        CHECK(strstr(asm_txt, "-5\n") != NULL);
        CHECK(strstr(asm_txt, "-500\n") != NULL);
        CHECK(strstr(asm_txt, "251") == NULL && strstr(asm_txt, "65036") == NULL);
        free(asm_txt);
        bfx_destroy(&fx);

        CHECK(assert_diff_o0_vs_opt(narrow_src, s_o0, s_opt, &stats));
        /* -5 + -500 + (1 + 8 - 7 - 300) = -505 - 298 = -803 */
        CHECK(s_opt->mmio[(0xFFFFFC60u - 0xFFFFFC00u) >> 1] == (uint16_t)(-803));
    }

    /* 4.5 独立 BIOS 汇编文件 bios/minisys_bios.s 双模式汇编与向量地址回归校验 */
    {
        size_t bios_len = 0;
        uint8_t *bios_raw = linker_read_file("bios/minisys_bios.s", &bios_len);
        char *bios_src;
        MinisysAssembler as_bios;
        CHECK(bios_raw != NULL && bios_len > 0);
        bios_src = malloc(bios_len + 1);
        CHECK(bios_src != NULL);
        memcpy(bios_src, bios_raw, bios_len);
        bios_src[bios_len] = '\0';
        free(bios_raw);

        /* bios/minisys_bios.s 引用外部用户入口符号 main 与 interruptServer0/1，补三行最小 stub 验证独立汇编与向量定址 */
        {
            const char *stub = "\nmain:\ninterruptServer0:\ninterruptServer1:\n    ret\n";
            char *full_bios = malloc(bios_len + strlen(stub) + 1);
            size_t si;
            bool found_start = false, found_trap = false;
            CHECK(full_bios != NULL);
            memcpy(full_bios, bios_src, bios_len);
            memcpy(full_bios + bios_len, stub, strlen(stub) + 1);
            free(bios_src);

            minisys_assembler_init(&as_bios, 0, 0x100);
            minisys_assembler_set_rvc(&as_bios, true);
            CHECK(minisys_assemble_string(&as_bios, full_bios));
            for (si = 0; si < as_bios.symbol_count; si++) {
                if (strcmp(as_bios.symbols[si].name, "_start") == 0) {
                    CHECK(as_bios.symbols[si].address == 0x00000000u);
                    found_start = true;
                }
                if (strcmp(as_bios.symbols[si].name, "_trap_entry") == 0) {
                    CHECK(as_bios.symbols[si].address == 0x00000100u);
                    found_trap = true;
                }
            }
            CHECK(found_start && found_trap);
            minisys_assembler_destroy(&as_bios);
            free(full_bios);
        }
    }

    free(s_o0);
    free(s_opt);
    return true;
}

int main(void)
{
    if (!test_rv32_codegen_and_arch_opts()) return 1;
    if (!test_riscv_assembler_and_rvc()) return 1;
    if (!test_linker_and_system_image()) return 1;
    if (!test_execution_differential_and_bios()) return 1;
    puts("RV32 codegen, 4 arch optimizations, RV32IMC ISS differential checks, assembler, and linker tests passed.");
    return 0;
}
