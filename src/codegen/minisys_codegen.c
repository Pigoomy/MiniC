/**
 * Minisys-RV（RV32IMC + Zicsr）目标代码生成与架构相关优化实现
 *
 * 关键架构不变量：
 *   1. 寄存器角色严格遵循《MiniC-Minisys-RV 课程 ABI 规范 v1.0》：
 *        - a0..a7 (x10..x17)：前 8 个参数及 a0 标量返回值（窄类型保持 32 位有符号规范扩展）；
 *        - t0..t3 (x5..x7, x28) + s0..s11 (x8..x9, x18..x27)：供基本块寄存器分配器使用，
 *          其中跨 call 活跃的值只分配给 s0..s11，并在函数序言/尾声按实际使用掩码保存恢复；
 *        - t4, t5 (x29, x30)：专用于栈溢出槽/常量操作数装载暂存，绝不与分配池冲突；
 *        - t6 (x31)：专用于大栈帧偏移、32 位全局地址和大立即数物化暂存。
 *   2. 针对 Minisys-RV 硬件特性的四项优化：
 *        - MINISYS_BOPT_REG_ALLOC  ：基本块末次使用活跃期分配 + 全函数零读取局部标量槽与死写消去；
 *        - MINISYS_BOPT_IMM_FOLD   ：0xFFFF_FC00..0xFFFF_FFFF 外设窗口直接折叠为 offset(zero)
 *          单条 lhu/sh 指令；低区全局地址 (0..2047) 同样折叠为 offset(zero)；ALU 12 位立即数直折；
 *        - MINISYS_BOPT_LEAF_FRAME ：无 call 叶函数免保存 ra，零尺寸栈帧完全省略 sp 调整；
 *        - MINISYS_BOPT_SCHED      ：面向 rv_core 5 级流水线单周期 Load-Use 停顿的块内指令重排。
 */
#include "minisys_codegen.h"
#include "ttac_validate.h"
#include <assert.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------- RV32 物理寄存器编号 ---------- */
enum {
    RV_ZERO = 0,
    RV_RA   = 1,
    RV_SP   = 2,
    RV_GP   = 3,
    RV_TP   = 4,
    RV_T0   = 5,
    RV_T1   = 6,
    RV_T2   = 7,
    RV_S0   = 8,
    RV_S1   = 9,
    RV_A0   = 10,
    RV_A1   = 11,
    RV_A2   = 12,
    RV_A3   = 13,
    RV_A4   = 14,
    RV_A5   = 15,
    RV_A6   = 16,
    RV_A7   = 17,
    RV_S2   = 18,
    RV_S3   = 19,
    RV_S4   = 20,
    RV_S5   = 21,
    RV_S6   = 22,
    RV_S7   = 23,
    RV_S8   = 24,
    RV_S9   = 25,
    RV_S10  = 26,
    RV_S11  = 27,
    RV_T3   = 28,
    RV_T4   = 29, /* 专用源操作数暂存 1 */
    RV_T5   = 30, /* 专用源操作数暂存 2 */
    RV_T6   = 31  /* 专用地址/大立即数物化暂存 */
};

static const char *rv_reg_name(int reg)
{
    static const char *const names[32] = {
        "zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2",
        "s0",   "s1", "a0", "a1", "a2", "a3", "a4", "a5",
        "a6",   "a7", "s2", "s3", "s4", "s5", "s6", "s7",
        "s8",   "s9", "s10","s11","t3", "t4", "t5", "t6"
    };
    return (reg >= 0 && reg < 32) ? names[reg] : "??";
}

static const int CALLER_TEMP_POOL[4] = {RV_T0, RV_T1, RV_T2, RV_T3};
static const int CALLEE_SAVED_POOL[12] = {
    RV_S0, RV_S1, RV_S2, RV_S3, RV_S4, RV_S5,
    RV_S6, RV_S7, RV_S8, RV_S9, RV_S10, RV_S11
};

MinisysMemoryMap minisys_memory_map_default(void)
{
    MinisysMemoryMap map;
    map.text_base   = MINISYS_TEXT_BASE;
    map.trap_vector = MINISYS_TRAP_VECTOR;
    map.data_base   = MINISYS_DATA_BASE;
    map.imem_bytes  = MINISYS_IMEM_BYTES;
    map.dmem_bytes  = MINISYS_DMEM_BYTES;
    map.initial_sp  = MINISYS_INITIAL_SP;
    map.stack_guard = MINISYS_STACK_GUARD;
    return map;
}

bool minisys_parse_backend_opt_flags(const char *spec, unsigned *flags_out)
{
    unsigned flags = 0;
    const char *cursor;
    if (spec == NULL || flags_out == NULL || spec[0] == '\0') return false;
    cursor = spec;
    while (*cursor != '\0') {
        const char *comma = strchr(cursor, ',');
        size_t len = comma != NULL ? (size_t)(comma - cursor) : strlen(cursor);
        if (len == 0) return false;
        if (len == 3 && strncmp(cursor, "all", 3) == 0) flags |= MINISYS_BOPT_ALL;
        else if (len == 4 && strncmp(cursor, "none", 4) == 0) flags = MINISYS_BOPT_NONE;
        else if (len == 9 && strncmp(cursor, "reg-alloc", 9) == 0) flags |= MINISYS_BOPT_REG_ALLOC;
        else if (len == 8 && strncmp(cursor, "imm-fold", 8) == 0) flags |= MINISYS_BOPT_IMM_FOLD;
        else if (len == 10 && strncmp(cursor, "leaf-frame", 10) == 0) flags |= MINISYS_BOPT_LEAF_FRAME;
        else if (len == 5 && strncmp(cursor, "sched", 5) == 0) flags |= MINISYS_BOPT_SCHED;
        else if (len == 3 && strncmp(cursor, "rvc", 3) == 0) flags |= MINISYS_BOPT_RVC;
        else return false;
        if (comma == NULL) break;
        cursor = comma + 1;
        if (*cursor == '\0') return false;
    }
    *flags_out = flags;
    return true;
}

bool minisys_codegen_stats_print(FILE *stream, const MinisysCodegenStats *stats)
{
    if (stream == NULL || stats == NULL) return false;
    return fprintf(stream,
                   "; rv32-codegen: funcs=%zu leaf_elided=%zu reg_temps=%zu "
                   "dead_locals=%zu imm_folded=%zu direct_mmio=%zu "
                   "load_use_sched=%zu rv_insts=%zu\n",
                   stats->functions_emitted, stats->leaf_frames_elided,
                   stats->reg_allocated_temps, stats->dead_locals_elided,
                   stats->imm_folded_ops, stats->direct_mmio_ops,
                   stats->load_use_scheduled, stats->total_rv_instructions) >= 0;
}

static bool fits_simm12(int64_t val)
{
    return val >= -2048 && val <= 2047;
}

/* ---------- 结构化机器指令表示（供 Load-Use 调度与汇编打印共用） ---------- */
typedef enum RvOp {
    RV_OP_ADD = 0, RV_OP_SUB, RV_OP_MUL, RV_OP_DIV, RV_OP_REM,
    RV_OP_AND, RV_OP_OR, RV_OP_XOR, RV_OP_SLL, RV_OP_SRA, RV_OP_SRL,
    RV_OP_SLT, RV_OP_SLTU,
    RV_OP_ADDI, RV_OP_ANDI, RV_OP_ORI, RV_OP_XORI,
    RV_OP_SLLI, RV_OP_SRAI, RV_OP_SRLI, RV_OP_SLTI, RV_OP_SLTIU,
    RV_OP_LI, RV_OP_LA, RV_OP_MV, RV_OP_SEQZ, RV_OP_SNEZ,
    RV_OP_LB, RV_OP_LH, RV_OP_LW, RV_OP_LBU, RV_OP_LHU,
    RV_OP_SB, RV_OP_SH, RV_OP_SW,
    RV_OP_BEQ, RV_OP_BNE, RV_OP_BLT, RV_OP_BGE,
    RV_OP_J, RV_OP_CALL, RV_OP_RET
} RvOp;

typedef struct RvInst {
    RvOp op;
    int rd;
    int rs1;
    int rs2;
    int32_t imm;
    char target[128];
    bool is_volatile;
} RvInst;

typedef struct RvBlockBuf {
    RvInst *insts;
    size_t count;
    size_t cap;
} RvBlockBuf;

static bool rv_buf_emit(RvBlockBuf *buf, RvInst inst)
{
    if (buf->count == buf->cap) {
        size_t next_cap = buf->cap == 0 ? 32 : buf->cap * 2;
        RvInst *grown = realloc(buf->insts, next_cap * sizeof(*grown));
        if (grown == NULL) return false;
        buf->insts = grown;
        buf->cap = next_cap;
    }
    buf->insts[buf->count++] = inst;
    return true;
}

static RvInst make_rv(RvOp op, int rd, int rs1, int rs2, int32_t imm,
                      const char *target, bool is_vol)
{
    RvInst inst;
    memset(&inst, 0, sizeof(inst));
    inst.op = op;
    inst.rd = rd;
    inst.rs1 = rs1;
    inst.rs2 = rs2;
    inst.imm = imm;
    inst.is_volatile = is_vol;
    if (target != NULL) {
        size_t tlen = strlen(target);
        if (tlen >= sizeof(inst.target)) tlen = sizeof(inst.target) - 1;
        memcpy(inst.target, target, tlen);
        inst.target[tlen] = '\0';
    }
    return inst;
}

static bool rv_inst_is_load(const RvInst *inst)
{
    return inst->op == RV_OP_LB || inst->op == RV_OP_LH ||
           inst->op == RV_OP_LW || inst->op == RV_OP_LBU || inst->op == RV_OP_LHU;
}

static bool rv_inst_is_store(const RvInst *inst)
{
    return inst->op == RV_OP_SB || inst->op == RV_OP_SH || inst->op == RV_OP_SW;
}

static bool rv_inst_is_branch_or_call(const RvInst *inst)
{
    return inst->op == RV_OP_BEQ || inst->op == RV_OP_BNE ||
           inst->op == RV_OP_BLT || inst->op == RV_OP_BGE ||
           inst->op == RV_OP_J || inst->op == RV_OP_CALL || inst->op == RV_OP_RET;
}

static uint32_t reg_bit(int reg)
{
    return (reg > 0 && reg < 32) ? (UINT32_C(1) << (unsigned)reg) : 0u;
}

static void rv_inst_reg_masks(const RvInst *inst, uint32_t *defs_out, uint32_t *uses_out)
{
    uint32_t defs = 0;
    uint32_t uses = 0;
    switch (inst->op) {
    case RV_OP_ADD: case RV_OP_SUB: case RV_OP_MUL: case RV_OP_DIV: case RV_OP_REM:
    case RV_OP_AND: case RV_OP_OR:  case RV_OP_XOR: case RV_OP_SLL: case RV_OP_SRA:
    case RV_OP_SRL: case RV_OP_SLT: case RV_OP_SLTU:
        defs = reg_bit(inst->rd);
        uses = reg_bit(inst->rs1) | reg_bit(inst->rs2);
        break;
    case RV_OP_ADDI: case RV_OP_ANDI: case RV_OP_ORI:  case RV_OP_XORI:
    case RV_OP_SLLI: case RV_OP_SRAI: case RV_OP_SRLI: case RV_OP_SLTI:
    case RV_OP_SLTIU: case RV_OP_MV:  case RV_OP_SEQZ: case RV_OP_SNEZ:
    case RV_OP_LB:   case RV_OP_LH:   case RV_OP_LW:   case RV_OP_LBU: case RV_OP_LHU:
        defs = reg_bit(inst->rd);
        uses = reg_bit(inst->rs1);
        break;
    case RV_OP_LI: case RV_OP_LA:
        defs = reg_bit(inst->rd);
        break;
    case RV_OP_SB: case RV_OP_SH: case RV_OP_SW:
    case RV_OP_BEQ: case RV_OP_BNE: case RV_OP_BLT: case RV_OP_BGE:
        uses = reg_bit(inst->rs1) | reg_bit(inst->rs2);
        break;
    case RV_OP_CALL:
        /* 调用可能读写全部 caller-saved 寄存器与栈顶 */
        defs = UINT32_C(0xF003FCE2); /* ra, t0..t6, a0..a7 */
        uses = UINT32_C(0x0003FC04); /* sp, a0..a7 */
        break;
    case RV_OP_RET:
        uses = reg_bit(RV_RA) | reg_bit(RV_SP) | reg_bit(RV_A0);
        break;
    case RV_OP_J:
        break;
    }
    *defs_out = defs;
    *uses_out = uses;
}

/* 面向 5 级流水线单周期 Load-Use 冒险的块内指令重排 */
static size_t schedule_load_use_block(RvBlockBuf *buf)
{
    size_t scheduled = 0;
    size_t i;
    if (buf->count < 3) return 0;

    for (i = 0; i + 2 < buf->count; i++) {
        const RvInst *ld = &buf->insts[i];
        uint32_t ld_def = 0, ld_use = 0;
        uint32_t next_def = 0, next_use = 0;
        uint32_t acc_defs = 0, acc_uses = 0;
        bool seen_store = false;
        size_t cand;

        if (!rv_inst_is_load(ld) || ld->is_volatile || ld->rd <= 0) continue;
        rv_inst_reg_masks(ld, &ld_def, &ld_use);
        rv_inst_reg_masks(&buf->insts[i + 1], &next_def, &next_use);
        if ((next_use & ld_def) == 0) continue; /* 无紧邻 Load-Use 冒险 */

        acc_defs = next_def;
        acc_uses = next_use;
        seen_store = rv_inst_is_store(&buf->insts[i + 1]);

        /* 在同一基本块内向前扫描至多 6 条指令，寻找与中间区间完全独立的安全填充指令 */
        for (cand = i + 2; cand < buf->count && cand <= i + 7; cand++) {
            const RvInst *ci = &buf->insts[cand];
            uint32_t c_def = 0, c_use = 0;
            if (rv_inst_is_branch_or_call(ci) || ci->is_volatile) break;
            /* 不跨越 store 移动内存指令，保守保证别名安全 */
            if (rv_inst_is_store(ci)) {
                seen_store = true;
                rv_inst_reg_masks(ci, &c_def, &c_use);
                acc_defs |= c_def;
                acc_uses |= c_use;
                continue;
            }
            if (rv_inst_is_load(ci) && seen_store) {
                rv_inst_reg_masks(ci, &c_def, &c_use);
                acc_defs |= c_def;
                acc_uses |= c_use;
                continue;
            }
            rv_inst_reg_masks(ci, &c_def, &c_use);
            /* cand 不能读取 ld 的结果，且不能与 [i+1 .. cand-1] 产生 RAW / WAR / WAW 冲突 */
            if ((c_use & ld_def) == 0 &&
                (c_def & ld_def) == 0 &&
                (c_use & acc_defs) == 0 &&
                (c_def & (acc_defs | acc_uses)) == 0) {
                RvInst picked = *ci;
                memmove(&buf->insts[i + 2], &buf->insts[i + 1],
                        (cand - (i + 1)) * sizeof(RvInst));
                buf->insts[i + 1] = picked;
                scheduled++;
                break;
            }
            acc_defs |= c_def;
            acc_uses |= c_use;
        }
    }
    return scheduled;
}

static const char *rv_op_mnemonic(RvOp op)
{
    switch (op) {
    case RV_OP_ADD: return "add";
    case RV_OP_SUB: return "sub";
    case RV_OP_MUL: return "mul";
    case RV_OP_DIV: return "div";
    case RV_OP_REM: return "rem";
    case RV_OP_AND: return "and";
    case RV_OP_OR:  return "or";
    case RV_OP_XOR: return "xor";
    case RV_OP_SLL: return "sll";
    case RV_OP_SRA: return "sra";
    case RV_OP_SRL: return "srl";
    case RV_OP_SLT: return "slt";
    case RV_OP_SLTU:return "sltu";
    case RV_OP_ADDI:return "addi";
    case RV_OP_ANDI:return "andi";
    case RV_OP_ORI: return "ori";
    case RV_OP_XORI:return "xori";
    case RV_OP_SLLI:return "slli";
    case RV_OP_SRAI:return "srai";
    case RV_OP_SRLI:return "srli";
    case RV_OP_SLTI:return "slti";
    case RV_OP_SLTIU:return "sltiu";
    case RV_OP_LI:  return "li";
    case RV_OP_LA:  return "la";
    case RV_OP_MV:  return "mv";
    case RV_OP_SEQZ:return "seqz";
    case RV_OP_SNEZ:return "snez";
    case RV_OP_LB:  return "lb";
    case RV_OP_LH:  return "lh";
    case RV_OP_LW:  return "lw";
    case RV_OP_LBU: return "lbu";
    case RV_OP_LHU: return "lhu";
    case RV_OP_SB:  return "sb";
    case RV_OP_SH:  return "sh";
    case RV_OP_SW:  return "sw";
    case RV_OP_BEQ: return "beq";
    case RV_OP_BNE: return "bne";
    case RV_OP_BLT: return "blt";
    case RV_OP_BGE: return "bge";
    case RV_OP_J:   return "j";
    case RV_OP_CALL:return "call";
    case RV_OP_RET: return "ret";
    }
    return "nop";
}

static bool print_rv_inst(FILE *stream, const RvInst *inst)
{
    const char *m = rv_op_mnemonic(inst->op);
    switch (inst->op) {
    case RV_OP_ADD: case RV_OP_SUB: case RV_OP_MUL: case RV_OP_DIV: case RV_OP_REM:
    case RV_OP_AND: case RV_OP_OR:  case RV_OP_XOR: case RV_OP_SLL: case RV_OP_SRA:
    case RV_OP_SRL: case RV_OP_SLT: case RV_OP_SLTU:
        return fprintf(stream, "    %-6s %s, %s, %s\n", m,
                       rv_reg_name(inst->rd), rv_reg_name(inst->rs1),
                       rv_reg_name(inst->rs2)) >= 0;

    case RV_OP_ADDI: case RV_OP_ANDI: case RV_OP_ORI:  case RV_OP_XORI:
    case RV_OP_SLLI: case RV_OP_SRAI: case RV_OP_SRLI: case RV_OP_SLTI:
    case RV_OP_SLTIU:
        return fprintf(stream, "    %-6s %s, %s, %" PRId32 "\n", m,
                       rv_reg_name(inst->rd), rv_reg_name(inst->rs1),
                       inst->imm) >= 0;

    case RV_OP_LI:
        return fprintf(stream, "    %-6s %s, %" PRId32 "\n", m,
                       rv_reg_name(inst->rd), inst->imm) >= 0;

    case RV_OP_LA:
        return fprintf(stream, "    %-6s %s, %s\n", m,
                       rv_reg_name(inst->rd), inst->target) >= 0;

    case RV_OP_MV: case RV_OP_SEQZ: case RV_OP_SNEZ:
        return fprintf(stream, "    %-6s %s, %s\n", m,
                       rv_reg_name(inst->rd), rv_reg_name(inst->rs1)) >= 0;

    case RV_OP_LB: case RV_OP_LH: case RV_OP_LW: case RV_OP_LBU: case RV_OP_LHU:
        return fprintf(stream, "    %-6s %s, %" PRId32 "(%s)\n", m,
                       rv_reg_name(inst->rd), inst->imm,
                       rv_reg_name(inst->rs1)) >= 0;

    case RV_OP_SB: case RV_OP_SH: case RV_OP_SW:
        return fprintf(stream, "    %-6s %s, %" PRId32 "(%s)\n", m,
                       rv_reg_name(inst->rs2), inst->imm,
                       rv_reg_name(inst->rs1)) >= 0;

    case RV_OP_BEQ: case RV_OP_BNE: case RV_OP_BLT: case RV_OP_BGE:
        return fprintf(stream, "    %-6s %s, %s, %s\n", m,
                       rv_reg_name(inst->rs1), rv_reg_name(inst->rs2),
                       inst->target) >= 0;

    case RV_OP_J: case RV_OP_CALL:
        return fprintf(stream, "    %-6s %s\n", m, inst->target) >= 0;

    case RV_OP_RET:
        return fputs("    ret\n", stream) >= 0;
    }
    return false;
}

/* ---------- 全局数据段布局与外部符号检查 ---------- */
typedef struct GlobalSymbolLayout {
    const TtacGlobal *global;
    char asm_label[128];
    uint32_t offset;
    uint32_t address;
    uint32_t byte_size;
} GlobalSymbolLayout;

typedef struct ModuleLayout {
    uint32_t data_base;
    uint32_t total_data_bytes;
    GlobalSymbolLayout *globals;
    size_t global_count;
} ModuleLayout;

static void format_global_asm_label(char *buf, size_t buf_size, const char *ttac_name)
{
    /* 全局对象统一加 _g_ 前缀，彻底避免与指令助记符或同名函数标签冲突，且在符号表中清晰可读。 */
    snprintf(buf, buf_size, "_g_%s", ttac_name);
}

static void format_block_asm_label(char *buf, size_t buf_size,
                                   const char *func_name, const char *block_label)
{
    snprintf(buf, buf_size, ".L%s_%s", func_name, block_label);
}

static bool build_module_layout(const TtacModule *module, uint32_t data_base,
                                uint64_t max_end_addr, bool allow_undefined_calls,
                                ModuleLayout *layout_out)
{
    const TtacGlobal *g;
    const TtacFunction *fn;
    uint64_t offset = 0;
    size_t idx = 0;

    memset(layout_out, 0, sizeof(*layout_out));
    layout_out->data_base = data_base;
    if ((data_base & 3u) != 0) return false;

    /* 检查是否存在调用未定义的外部 declare func */
    if (!allow_undefined_calls) {
        for (fn = module->functions; fn != NULL; fn = fn->next) {
            const TtacBlock *b;
            if (!fn->is_definition) continue;
            for (b = fn->blocks; b != NULL; b = b->next) {
                const TtacInst *inst;
                for (inst = b->first_inst; inst != NULL; inst = inst->next) {
                    if (inst->opcode == TTAC_OP_CALL) {
                        const char *callee_name = inst->operands[0].name;
                        const TtacFunction *cf;
                        bool defined = false;
                        for (cf = module->functions; cf != NULL; cf = cf->next) {
                            if (cf->is_definition && strcmp(cf->name, callee_name) == 0) {
                                defined = true;
                                break;
                            }
                        }
                        if (!defined) return false;
                    }
                }
            }
        }
    }

    if (module->global_count > 0) {
        layout_out->globals = calloc(module->global_count, sizeof(*layout_out->globals));
        if (layout_out->globals == NULL) return false;
    }
    layout_out->global_count = module->global_count;

    for (g = module->globals; g != NULL; g = g->next, idx++) {
        uint64_t sz = ttac_type_byte_size(g->type);
        TtacType elem = g->type.kind == TTAC_TYPE_ARRAY
            ? (TtacType){g->type.element, TTAC_TYPE_INVALID, false, 0}
            : g->type;
        uint64_t align = ttac_type_byte_size(elem);
        if (align == 0 || sz == 0) {
            free(layout_out->globals);
            layout_out->globals = NULL;
            return false;
        }
        offset = (offset + align - 1u) & ~(align - 1u);
        if (offset > UINT32_MAX || (uint64_t)data_base + offset + sz > max_end_addr) {
            free(layout_out->globals);
            layout_out->globals = NULL;
            return false;
        }
        layout_out->globals[idx].global = g;
        format_global_asm_label(layout_out->globals[idx].asm_label,
                                sizeof(layout_out->globals[idx].asm_label), g->name);
        layout_out->globals[idx].offset = (uint32_t)offset;
        layout_out->globals[idx].address = data_base + (uint32_t)offset;
        layout_out->globals[idx].byte_size = (uint32_t)sz;
        offset += sz;
    }

    offset = (offset + 3u) & ~UINT64_C(3);
    if ((uint64_t)data_base + offset > max_end_addr) {
        free(layout_out->globals);
        layout_out->globals = NULL;
        return false;
    }
    layout_out->total_data_bytes = (uint32_t)offset;
    return true;
}

static const GlobalSymbolLayout *find_global_layout(const ModuleLayout *layout, const char *name)
{
    size_t i;
    for (i = 0; i < layout->global_count; i++) {
        if (strcmp(layout->globals[i].global->name, name) == 0)
            return &layout->globals[i];
    }
    return NULL;
}

/* ---------- 单函数栈帧规划与寄存器分配 ---------- */
typedef struct LocalSlotPlan {
    const TtacLocal *local;
    bool elided;
    int promoted_param_index; /* >= 0 表示全函数只读形参副本槽，所有跨块 load 直接复用该形参寄存器 */
    int32_t sp_offset;
    uint32_t byte_size;
} LocalSlotPlan;

typedef struct ValueLocation {
    const char *name;
    bool is_param;
    uint32_t param_index;
    int reg;                  /* >= 0 表示分配到物理寄存器，-1 表示驻留栈槽 */
    int32_t sp_offset;        /* reg == -1 时的栈偏移（相对当前函数固定 sp） */
    int def_block;
    int def_inst;
    int last_use_inst;
    bool used_cross_block;
    bool crosses_call;
    size_t total_uses;
} ValueLocation;

typedef struct FunctionCodegenPlan {
    const TtacFunction *func;
    bool is_leaf;
    bool save_ra;
    uint32_t saved_s_mask;    /* bit i 对应 CALLEE_SAVED_POOL[i] */
    int32_t ra_offset;
    int32_t s_offsets[12];
    int32_t frame_bytes;
    LocalSlotPlan *locals;
    size_t local_count;
    ValueLocation *values;
    size_t value_count;
    RvBlockBuf *block_bufs;
    size_t block_count;
} FunctionCodegenPlan;

static void destroy_function_plan(FunctionCodegenPlan *plan)
{
    size_t i;
    if (plan == NULL) return;
    if (plan->block_bufs != NULL) {
        for (i = 0; i < plan->block_count; i++) free(plan->block_bufs[i].insts);
        free(plan->block_bufs);
    }
    free(plan->locals);
    free(plan->values);
    memset(plan, 0, sizeof(*plan));
}

static int find_value_loc_index(const FunctionCodegenPlan *plan, const char *name)
{
    size_t i;
    if (name == NULL) return -1;
    for (i = 0; i < plan->value_count; i++) {
        if (strcmp(plan->values[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static const LocalSlotPlan *find_local_slot(const FunctionCodegenPlan *plan, const char *name)
{
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0; i < plan->local_count; i++) {
        if (strcmp(plan->locals[i].local->name, name) == 0) return &plan->locals[i];
    }
    return NULL;
}

static bool plan_function_frame_and_regs(const TtacFunction *fn, unsigned bopt,
                                         MinisysCodegenStats *stats,
                                         FunctionCodegenPlan *plan)
{
    const TtacLocal *loc;
    const TtacParam *par;
    const TtacBlock *blk;
    size_t idx;
    size_t total_defs;
    bool has_dyn_vol_load = false;
    int b_idx;
    int64_t frame_cursor = 0;

    memset(plan, 0, sizeof(*plan));
    plan->func = fn;
    plan->is_leaf = true;
    plan->ra_offset = -1;
    for (idx = 0; idx < 12; idx++) plan->s_offsets[idx] = -1;

    /* 1. 扫描函数体：识别是否为叶函数、是否存在可能命中栈的动态 volatile 读取、统计临时值数量 */
    total_defs = fn->param_count;
    for (blk = fn->blocks; blk != NULL; blk = blk->next) {
        const TtacInst *inst;
        for (inst = blk->first_inst; inst != NULL; inst = inst->next) {
            if (inst->opcode == TTAC_OP_CALL) plan->is_leaf = false;
            if (inst->opcode == TTAC_OP_VOLATILE_LOAD16) {
                if (inst->operands[0].kind != TTAC_OPERAND_CONST) {
                    has_dyn_vol_load = true;
                } else {
                    uint32_t addr = ttac_const_bits(ttac_type_i32(),
                                                    inst->operands[0].const_value);
                    if (addr < UINT32_C(0xFFFFFC00)) has_dyn_vol_load = true;
                }
            }
            if (inst->result.kind == TTAC_OPERAND_TEMP) total_defs++;
        }
    }

    plan->local_count = fn->local_count;
    if (plan->local_count > 0) {
        plan->locals = calloc(plan->local_count, sizeof(*plan->locals));
        if (plan->locals == NULL) return false;
    }
    plan->values = calloc(total_defs + 1, sizeof(*plan->values));
    plan->block_count = fn->block_count;
    plan->block_bufs = calloc(plan->block_count + 1, sizeof(*plan->block_bufs));
    if (plan->values == NULL || plan->block_bufs == NULL) {
        destroy_function_plan(plan);
        return false;
    }

    /* 2. 初始化局部对象记录，并在开启 reg-alloc 时识别：
     *    a) 全函数零读取的死局部标量槽；
     *    b) 全函数仅在入口块由前 8 个形参初始化一次、无任何其他写入的只读形参副本槽（跨块直接复用形参寄存器）！
     */
    idx = 0;
    for (loc = fn->locals; loc != NULL; loc = loc->next, idx++) {
        uint64_t sz = ttac_type_byte_size(loc->type);
        size_t read_refs = 0;
        size_t store_refs = 0;
        bool escaped = false;
        const TtacInst *entry_store = NULL;
        if (sz == 0 || sz > INT32_MAX) {
            destroy_function_plan(plan);
            return false;
        }
        plan->locals[idx].local = loc;
        plan->locals[idx].promoted_param_index = -1;
        plan->locals[idx].byte_size = (uint32_t)sz;
        if ((bopt & MINISYS_BOPT_REG_ALLOC) != 0 &&
            !has_dyn_vol_load && ttac_type_is_integer(loc->type)) {
            for (blk = fn->blocks; blk != NULL; blk = blk->next) {
                const TtacInst *inst;
                for (inst = blk->first_inst; inst != NULL; inst = inst->next) {
                    uint32_t k;
                    for (k = 0; k < inst->operand_count; k++) {
                        if (inst->operands[k].kind == TTAC_OPERAND_LOCAL_ADDR &&
                            strcmp(inst->operands[k].name, loc->name) == 0) {
                            if (inst->opcode == TTAC_OP_STORE && k == 1) {
                                store_refs++;
                                if (blk == fn->blocks) entry_store = inst;
                            } else if (inst->opcode == TTAC_OP_LOAD && k == 0) {
                                read_refs++;
                            } else {
                                escaped = true;
                            }
                        }
                    }
                }
            }
            if (!escaped && read_refs == 0) {
                plan->locals[idx].elided = true;
                if (stats != NULL) stats->dead_locals_elided++;
            } else if (!escaped && store_refs == 1 && entry_store != NULL &&
                       ttac_type_equal(entry_store->op_type, loc->type) &&
                       entry_store->operands[0].kind == TTAC_OPERAND_PARAM) {
                int p_idx = 0;
                int matched_p = -1;
                for (par = fn->params; par != NULL && p_idx < 8; par = par->next, p_idx++) {
                    if (strcmp(par->name, entry_store->operands[0].name) == 0 &&
                        ttac_type_equal(par->type, loc->type)) {
                        matched_p = p_idx;
                        break;
                    }
                }
                if (matched_p >= 0) {
                    const TtacInst *e_it;
                    bool load_before = false;
                    for (e_it = fn->blocks->first_inst; e_it != NULL; e_it = e_it->next) {
                        if (e_it == entry_store) break;
                        if (e_it->opcode == TTAC_OP_LOAD &&
                            e_it->operands[0].kind == TTAC_OPERAND_LOCAL_ADDR &&
                            strcmp(e_it->operands[0].name, loc->name) == 0) {
                            load_before = true;
                            break;
                        }
                    }
                    if (!load_before) {
                        plan->locals[idx].elided = true;
                        plan->locals[idx].promoted_param_index = matched_p;
                        if (stats != NULL) stats->dead_locals_elided++;
                    }
                }
            }
        }
    }

    /* 3. 建立 %arg.* 与 %t* 的定义/末次使用/跨调用活跃信息（注意跳过已消去死局部槽的 store 使用！） */
    idx = 0;
    for (par = fn->params; par != NULL; par = par->next, idx++) {
        plan->values[idx].name = par->name;
        plan->values[idx].is_param = true;
        plan->values[idx].param_index = (uint32_t)idx;
        plan->values[idx].reg = -1;
        plan->values[idx].def_block = 0;
        plan->values[idx].def_inst = -1;
        plan->values[idx].last_use_inst = -1;
    }
    b_idx = 0;
    for (blk = fn->blocks; blk != NULL; blk = blk->next, b_idx++) {
        const TtacInst *inst;
        int i_idx = 0;
        for (inst = blk->first_inst; inst != NULL; inst = inst->next, i_idx++) {
            if (inst->result.kind == TTAC_OPERAND_TEMP) {
                plan->values[idx].name = inst->result.name;
                plan->values[idx].is_param = false;
                plan->values[idx].reg = -1;
                plan->values[idx].def_block = b_idx;
                plan->values[idx].def_inst = i_idx;
                plan->values[idx].last_use_inst = i_idx;
                idx++;
            }
        }
    }
    plan->value_count = idx;

    b_idx = 0;
    for (blk = fn->blocks; blk != NULL; blk = blk->next, b_idx++) {
        const TtacInst *inst;
        int i_idx = 0;
        for (inst = blk->first_inst; inst != NULL; inst = inst->next, i_idx++) {
            uint32_t k;
            /* 若该指令是对已提升只读形参槽的 load，将其计入对应形参的使用次数与活跃期！ */
            if (inst->opcode == TTAC_OP_LOAD &&
                inst->operands[0].kind == TTAC_OPERAND_LOCAL_ADDR) {
                const LocalSlotPlan *lsp = find_local_slot(plan, inst->operands[0].name);
                if (lsp != NULL && lsp->promoted_param_index >= 0) {
                    int pv = lsp->promoted_param_index;
                    plan->values[pv].total_uses++;
                    if (plan->values[pv].def_block != b_idx) {
                        plan->values[pv].used_cross_block = true;
                    } else if (i_idx > plan->values[pv].last_use_inst) {
                        plan->values[pv].last_use_inst = i_idx;
                    }
                    continue;
                }
            }
            /* 若该指令是对已消去死局部标量槽的 store，不计入其源操作数活跃期！ */
            if (inst->opcode == TTAC_OP_STORE &&
                inst->operands[1].kind == TTAC_OPERAND_LOCAL_ADDR) {
                const LocalSlotPlan *lsp = find_local_slot(plan, inst->operands[1].name);
                if (lsp != NULL && lsp->elided) continue;
            }
            for (k = 0; k < inst->operand_count; k++) {
                TtacOperand op = inst->operands[k];
                if (op.kind == TTAC_OPERAND_TEMP || op.kind == TTAC_OPERAND_PARAM) {
                    int v = find_value_loc_index(plan, op.name);
                    if (v >= 0) {
                        plan->values[v].total_uses++;
                        if (plan->values[v].def_block != b_idx) {
                            plan->values[v].used_cross_block = true;
                        } else if (i_idx > plan->values[v].last_use_inst) {
                            plan->values[v].last_use_inst = i_idx;
                        }
                    }
                }
            }
        }
    }

    /* 检测同块内活跃区间 (def_inst, last_use_inst) 是否跨越 call 指令 */
    b_idx = 0;
    for (blk = fn->blocks; blk != NULL; blk = blk->next, b_idx++) {
        const TtacInst *inst;
        int i_idx = 0;
        for (inst = blk->first_inst; inst != NULL; inst = inst->next, i_idx++) {
            if (inst->opcode == TTAC_OP_CALL) {
                size_t v;
                for (v = 0; v < plan->value_count; v++) {
                    if (plan->values[v].def_block == b_idx &&
                        plan->values[v].def_inst < i_idx &&
                        plan->values[v].last_use_inst > i_idx) {
                        plan->values[v].crosses_call = true;
                    }
                }
            }
        }
    }

    /* 4. 寄存器分配（当启用 MINISYS_BOPT_REG_ALLOC 时） */
    if ((bopt & MINISYS_BOPT_REG_ALLOC) != 0) {
        /* 4a. 前 8 个传入形参 %arg.0..7：
         *   - 若在本函数内零使用：不占栈也不保存；
         *   - 若函数为叶函数（不含任何 call）：直接原地驻留 a0..a7，零拷贝零栈槽；
         *   - 若为含 call 的非叶函数：优先拷入 s0..s11，彻底消除调用传参时 a0..a7 互相覆盖风险。
         */
        uint32_t reserved_param_s_mask = 0;
        for (idx = 0; idx < fn->param_count && idx < 8; idx++) {
            ValueLocation *vl = &plan->values[idx];
            if (vl->total_uses == 0) continue;
            if (plan->is_leaf) {
                vl->reg = RV_A0 + (int)idx;
            } else {
                int s;
                for (s = 0; s < 12; s++) {
                    if ((reserved_param_s_mask & (1u << (unsigned)s)) == 0) {
                        reserved_param_s_mask |= (1u << (unsigned)s);
                        plan->saved_s_mask |= (1u << (unsigned)s);
                        vl->reg = CALLEE_SAVED_POOL[s];
                        break;
                    }
                }
            }
        }

        /* 4b. 逐基本块对块内单次定义临时值执行线性活跃期扫描寄存器分配 */
        b_idx = 0;
        for (blk = fn->blocks; blk != NULL; blk = blk->next, b_idx++) {
            int caller_busy_until[4] = {-1, -1, -1, -1};
            int callee_busy_until[12];
            const TtacInst *inst;
            int i_idx = 0;
            int r;
            for (r = 0; r < 12; r++) {
                callee_busy_until[r] = (reserved_param_s_mask & (1u << (unsigned)r)) != 0
                    ? INT32_MAX : -1;
            }

            for (inst = blk->first_inst; inst != NULL; inst = inst->next, i_idx++) {
                int v;
                ValueLocation *vl;
                if (inst->result.kind != TTAC_OPERAND_TEMP) continue;
                v = find_value_loc_index(plan, inst->result.name);
                if (v < 0) continue;
                vl = &plan->values[v];
                if (vl->used_cross_block) continue; /* 跨块临时值保守放入栈槽 */
                if (vl->total_uses == 0) {
                    /* 结果无后续读取：call 原地留在 a0（免除冗余 mv）；
                     * volatile_load16 等直接写入硬连线 zero（触发外设读清标志且绝不污染活跃的 t0）。
                     */
                    vl->reg = (inst->opcode == TTAC_OP_CALL) ? RV_A0 : RV_ZERO;
                    continue;
                }
                if (!vl->crosses_call) {
                    for (r = 0; r < 4; r++) {
                        if (caller_busy_until[r] <= i_idx) {
                            vl->reg = CALLER_TEMP_POOL[r];
                            caller_busy_until[r] = vl->last_use_inst;
                            if (stats != NULL) stats->reg_allocated_temps++;
                            break;
                        }
                    }
                }
                if (vl->reg < 0) {
                    for (r = 0; r < 12; r++) {
                        if (callee_busy_until[r] <= i_idx) {
                            vl->reg = CALLEE_SAVED_POOL[r];
                            callee_busy_until[r] = vl->last_use_inst;
                            plan->saved_s_mask |= (1u << (unsigned)r);
                            if (stats != NULL) stats->reg_allocated_temps++;
                            break;
                        }
                    }
                }
            }
        }
    }

    /* 5. 计算固定活动记录栈帧布局 [sp, SP_in)（全非负偏移，按自然对齐排列） */
    plan->save_ra = !((bopt & MINISYS_BOPT_LEAF_FRAME) != 0 && plan->is_leaf);
    if (!plan->save_ra && stats != NULL) stats->leaf_frames_elided++;

    /* 5a. 用户及形参局部对象槽 */
    for (idx = 0; idx < plan->local_count; idx++) {
        TtacType lt = plan->locals[idx].local->type;
        TtacType elem = lt.kind == TTAC_TYPE_ARRAY
            ? (TtacType){lt.element, TTAC_TYPE_INVALID, false, 0}
            : lt;
        int64_t align = (int64_t)ttac_type_byte_size(elem);
        if (plan->locals[idx].elided) continue;
        if (align < 1) align = 1;
        frame_cursor = (frame_cursor + align - 1) & ~(align - 1);
        plan->locals[idx].sp_offset = (int32_t)frame_cursor;
        frame_cursor += (int64_t)plan->locals[idx].byte_size;
    }

    /* 5b. 未驻留寄存器的虚拟值 / 形参后备栈槽（每槽 4 字节对齐） */
    frame_cursor = (frame_cursor + 3) & ~INT64_C(3);
    for (idx = 0; idx < plan->value_count; idx++) {
        ValueLocation *vl = &plan->values[idx];
        if (vl->total_uses == 0) continue;
        if (vl->is_param && vl->param_index >= 8) {
            /* 第 9 个及以后参数位于调用者建立的传入区：SP_in + 4*(K-8)（稍后加 frame_bytes） */
            vl->sp_offset = -1;
            continue;
        }
        if (vl->reg < 0) {
            vl->sp_offset = (int32_t)frame_cursor;
            frame_cursor += 4;
        }
    }

    /* 5c. Callee-saved s0..s11 保存槽与 ra 保存槽置于帧顶 */
    for (idx = 0; idx < 12; idx++) {
        if ((plan->saved_s_mask & (1u << (unsigned)idx)) != 0) {
            plan->s_offsets[idx] = (int32_t)frame_cursor;
            frame_cursor += 4;
        }
    }
    if (plan->save_ra) {
        plan->ra_offset = (int32_t)frame_cursor;
        frame_cursor += 4;
    }

    /* 非零帧在启用 RVC 优化时向上对齐至 16 字节以命中 c.addi16sp，否则按 ABI 4 字节对齐 */
    if (frame_cursor > 0) {
        int64_t align_frame = (bopt & MINISYS_BOPT_RVC) != 0 ? 16 : 4;
        frame_cursor = (frame_cursor + align_frame - 1) & ~(align_frame - 1);
    }
    if (frame_cursor > INT32_MAX / 2) {
        destroy_function_plan(plan);
        return false;
    }
    plan->frame_bytes = (int32_t)frame_cursor;

    /* 回填第 9 个及以后栈传形参相对当前 sp 的精确偏移：frame_bytes + 4*(param_index - 8) */
    for (idx = 0; idx < plan->value_count; idx++) {
        ValueLocation *vl = &plan->values[idx];
        if (vl->is_param && vl->param_index >= 8) {
            vl->sp_offset = plan->frame_bytes + (int32_t)((vl->param_index - 8u) * 4u);
        }
    }
    return true;
}

/* ---------- 机器指令发射辅助（自动处理 >2047 大栈帧偏移与 32 位立即数） ---------- */
static bool emit_sp_adjust(RvBlockBuf *buf, int32_t delta)
{
    if (delta == 0) return true;
    if (fits_simm12(delta)) {
        return rv_buf_emit(buf, make_rv(RV_OP_ADDI, RV_SP, RV_SP, 0, delta, NULL, false));
    }
    if (!rv_buf_emit(buf, make_rv(RV_OP_LI, RV_T6, 0, 0, delta, NULL, false))) return false;
    return rv_buf_emit(buf, make_rv(RV_OP_ADD, RV_SP, RV_SP, RV_T6, 0, NULL, false));
}

static bool emit_mem_sp(RvBlockBuf *buf, RvOp op, int reg, int32_t offset)
{
    bool is_store = (op == RV_OP_SB || op == RV_OP_SH || op == RV_OP_SW);
    if (fits_simm12(offset)) {
        return rv_buf_emit(buf, is_store
            ? make_rv(op, 0, RV_SP, reg, offset, NULL, false)
            : make_rv(op, reg, RV_SP, 0, offset, NULL, false));
    }
    /* 大栈帧 (>2047) Load 直接借用目标 scratch 寄存器自身计算偏移，避免覆盖正在保存基址的 RV_T6 */
    if (!is_store && reg != RV_SP && reg != RV_ZERO) {
        if (!rv_buf_emit(buf, make_rv(RV_OP_LI, reg, 0, 0, offset, NULL, false))) return false;
        if (!rv_buf_emit(buf, make_rv(RV_OP_ADD, reg, RV_SP, reg, 0, NULL, false))) return false;
        return rv_buf_emit(buf, make_rv(op, reg, reg, 0, 0, NULL, false));
    }
    assert(!(is_store && reg == RV_T6));
    if (is_store && reg == RV_T6) return false;
    if (!rv_buf_emit(buf, make_rv(RV_OP_LI, RV_T6, 0, 0, offset, NULL, false))) return false;
    if (!rv_buf_emit(buf, make_rv(RV_OP_ADD, RV_T6, RV_SP, RV_T6, 0, NULL, false))) return false;
    return rv_buf_emit(buf, is_store
        ? make_rv(op, 0, RV_T6, reg, 0, NULL, false)
        : make_rv(op, reg, RV_T6, 0, 0, NULL, false));
}

static RvOp load_op_for_type(TtacType type)
{
    if (type.kind == TTAC_TYPE_I8) return RV_OP_LB;
    if (type.kind == TTAC_TYPE_I16) return RV_OP_LH;
    return RV_OP_LW;
}

static RvOp store_op_for_type(TtacType type)
{
    if (type.kind == TTAC_TYPE_I8) return RV_OP_SB;
    if (type.kind == TTAC_TYPE_I16) return RV_OP_SH;
    return RV_OP_SW;
}

/* 将值操作数加载/定位到物理寄存器（若已在寄存器则零指令直接返回该寄存器，否则装入 scratch_reg） */
static bool load_value_into_reg(RvBlockBuf *buf, const FunctionCodegenPlan *plan,
                                TtacOperand op, int scratch_reg, int *reg_out)
{
    if (op.kind == TTAC_OPERAND_CONST) {
        int32_t val = (int32_t)ttac_const_canonical_value(op.type, op.const_value);
        if (val == 0) {
            *reg_out = RV_ZERO;
            return true;
        }
        *reg_out = scratch_reg;
        return rv_buf_emit(buf, make_rv(RV_OP_LI, scratch_reg, 0, 0, val, NULL, false));
    }
    if (op.kind == TTAC_OPERAND_TEMP || op.kind == TTAC_OPERAND_PARAM) {
        int v = find_value_loc_index(plan, op.name);
        if (v < 0) return false;
        if (plan->values[v].reg >= 0) {
            *reg_out = plan->values[v].reg;
            return true;
        }
        *reg_out = scratch_reg;
        return emit_mem_sp(buf, RV_OP_LW, scratch_reg, plan->values[v].sp_offset);
    }
    return false;
}

/* 为指令结果挑选目标物理寄存器（寄存器驻留则直接写入目标寄存器，否则先写入 RV_T4 再回写栈槽） */
static int prepare_dest_reg(const FunctionCodegenPlan *plan, TtacOperand res,
                            int *spill_offset_out)
{
    int v = find_value_loc_index(plan, res.name);
    *spill_offset_out = -1;
    if (v >= 0 && plan->values[v].reg >= 0) {
        return plan->values[v].reg;
    }
    if (v >= 0 && plan->values[v].total_uses > 0) {
        *spill_offset_out = plan->values[v].sp_offset;
    }
    return RV_T4;
}

static bool commit_dest_reg(RvBlockBuf *buf, int rd, int spill_offset)
{
    if (spill_offset < 0) return true;
    return emit_mem_sp(buf, RV_OP_SW, rd, spill_offset);
}

/* 解析地址操作数为 (base_reg, simm12_offset)，充分利用 zero 基址与 sp 偏移折叠！ */
static bool resolve_address_base_offset(RvBlockBuf *buf, const ModuleLayout *mod_layout,
                                        const FunctionCodegenPlan *plan, unsigned bopt,
                                        TtacOperand addr_op, int addr_scratch,
                                        int *base_out, int32_t *offset_out,
                                        MinisysCodegenStats *stats)
{
    if (addr_op.kind == TTAC_OPERAND_LOCAL_ADDR) {
        const LocalSlotPlan *lsp = find_local_slot(plan, addr_op.name);
        if (lsp == NULL || lsp->elided) return false;
        if (fits_simm12(lsp->sp_offset)) {
            *base_out = RV_SP;
            *offset_out = lsp->sp_offset;
            return true;
        }
        if (!rv_buf_emit(buf, make_rv(RV_OP_LI, addr_scratch, 0, 0, lsp->sp_offset, NULL, false)))
            return false;
        if (!rv_buf_emit(buf, make_rv(RV_OP_ADD, addr_scratch, RV_SP, addr_scratch, 0, NULL, false)))
            return false;
        *base_out = addr_scratch;
        *offset_out = 0;
        return true;
    }

    if (addr_op.kind == TTAC_OPERAND_GLOBAL_ADDR) {
        const GlobalSymbolLayout *gl = find_global_layout(mod_layout, addr_op.name);
        if (gl == NULL) return false;
        if ((bopt & MINISYS_BOPT_IMM_FOLD) != 0 && gl->address <= 2047u) {
            *base_out = RV_ZERO;
            *offset_out = (int32_t)gl->address;
            if (stats != NULL) stats->imm_folded_ops++;
            return true;
        }
        if (!rv_buf_emit(buf, make_rv(RV_OP_LA, addr_scratch, 0, 0, 0, gl->asm_label, false)))
            return false;
        *base_out = addr_scratch;
        *offset_out = 0;
        return true;
    }

    if (addr_op.kind == TTAC_OPERAND_TEMP || addr_op.kind == TTAC_OPERAND_PARAM) {
        int ptr_reg = RV_ZERO;
        if (!load_value_into_reg(buf, plan, addr_op, addr_scratch, &ptr_reg))
            return false;
        *base_out = ptr_reg;
        *offset_out = 0;
        return true;
    }

    return false;
}

static bool emit_sign_extend_narrow(RvBlockBuf *buf, TtacType narrow_type, int dst_reg, int src_reg)
{
    int shift = narrow_type.kind == TTAC_TYPE_I8 ? 24 : 16;
    if (!rv_buf_emit(buf, make_rv(RV_OP_SLLI, dst_reg, src_reg, 0, shift, NULL, false)))
        return false;
    return rv_buf_emit(buf, make_rv(RV_OP_SRAI, dst_reg, dst_reg, 0, shift, NULL, false));
}

static bool emit_epilogue_and_ret(RvBlockBuf *buf, const FunctionCodegenPlan *plan)
{
    int s;
    for (s = 0; s < 12; s++) {
        if (plan->s_offsets[s] >= 0) {
            if (!emit_mem_sp(buf, RV_OP_LW, CALLEE_SAVED_POOL[s], plan->s_offsets[s]))
                return false;
        }
    }
    if (plan->save_ra) {
        if (!emit_mem_sp(buf, RV_OP_LW, RV_RA, plan->ra_offset)) return false;
    }
    if (!emit_sp_adjust(buf, plan->frame_bytes)) return false;
    return rv_buf_emit(buf, make_rv(RV_OP_RET, 0, 0, 0, 0, NULL, false));
}

/* ---------- 单函数 TTAC -> RV32 指令选择 ---------- */
static bool select_function_instructions(const ModuleLayout *mod_layout,
                                         FunctionCodegenPlan *plan,
                                         unsigned bopt,
                                         MinisysCodegenStats *stats)
{
    const TtacFunction *fn = plan->func;
    const TtacBlock *blk;
    const TtacInst *pending_params[256];
    size_t pending_count = 0;
    size_t b_idx = 0;

    for (blk = fn->blocks; blk != NULL; blk = blk->next, b_idx++) {
        RvBlockBuf *buf = &plan->block_bufs[b_idx];
        const TtacInst *inst;

        /* 函数入口块序言：分配固定帧，保存 ra 与实际使用的 s0..s11，落位需要的传入形参 */
        if (b_idx == 0) {
            int s;
            size_t p;
            if (!emit_sp_adjust(buf, -plan->frame_bytes)) return false;
            if (plan->save_ra) {
                if (!emit_mem_sp(buf, RV_OP_SW, RV_RA, plan->ra_offset)) return false;
            }
            for (s = 0; s < 12; s++) {
                if (plan->s_offsets[s] >= 0) {
                    if (!emit_mem_sp(buf, RV_OP_SW, CALLEE_SAVED_POOL[s], plan->s_offsets[s]))
                        return false;
                }
            }
            for (p = 0; p < fn->param_count && p < 8; p++) {
                const ValueLocation *vl = &plan->values[p];
                int incoming_reg = RV_A0 + (int)p;
                if (vl->total_uses == 0) continue;
                if (vl->reg >= 0) {
                    if (vl->reg != incoming_reg) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_MV, vl->reg, incoming_reg, 0, 0, NULL, false)))
                            return false;
                    }
                } else {
                    if (!emit_mem_sp(buf, RV_OP_SW, incoming_reg, vl->sp_offset))
                        return false;
                }
            }
        }

        pending_count = 0;
        for (inst = blk->first_inst; inst != NULL; inst = inst->next) {
            bool imm_fold = (bopt & MINISYS_BOPT_IMM_FOLD) != 0;

            switch (inst->opcode) {
            case TTAC_OP_COPY: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
                    int32_t c = (int32_t)ttac_const_canonical_value(inst->operands[0].type,
                                                                    inst->operands[0].const_value);
                    if (!rv_buf_emit(buf, make_rv(RV_OP_LI, rd, 0, 0, c, NULL, false)))
                        return false;
                } else {
                    int rs = RV_ZERO;
                    if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                        return false;
                    if (rd != rs && !rv_buf_emit(buf, make_rv(RV_OP_MV, rd, rs, 0, 0, NULL, false)))
                        return false;
                }
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_LOAD: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int base = RV_ZERO;
                int32_t off = 0;
                if (inst->operands[0].kind == TTAC_OPERAND_LOCAL_ADDR) {
                    const LocalSlotPlan *lsp = find_local_slot(plan, inst->operands[0].name);
                    if (lsp != NULL && lsp->promoted_param_index >= 0) {
                        int pv = lsp->promoted_param_index;
                        int preg = plan->values[pv].reg;
                        if (preg >= 0) {
                            if (rd != preg && rd != RV_ZERO &&
                                !rv_buf_emit(buf, make_rv(RV_OP_MV, rd, preg, 0, 0, NULL, false)))
                                return false;
                        } else {
                            if (!emit_mem_sp(buf, RV_OP_LW, rd, plan->values[pv].sp_offset))
                                return false;
                        }
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                }
                if (!resolve_address_base_offset(buf, mod_layout, plan, bopt,
                                                 inst->operands[0], RV_T6,
                                                 &base, &off, stats))
                    return false;
                if (!rv_buf_emit(buf, make_rv(load_op_for_type(inst->op_type),
                                              rd, base, 0, off, NULL, false)))
                    return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_STORE: {
                int val_reg = RV_ZERO;
                int base = RV_ZERO;
                int32_t off = 0;
                if (inst->operands[1].kind == TTAC_OPERAND_LOCAL_ADDR) {
                    const LocalSlotPlan *lsp = find_local_slot(plan, inst->operands[1].name);
                    if (lsp != NULL && lsp->elided) break;
                }
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &val_reg))
                    return false;
                if (!resolve_address_base_offset(buf, mod_layout, plan, bopt,
                                                 inst->operands[1], RV_T6,
                                                 &base, &off, stats))
                    return false;
                if (!rv_buf_emit(buf, make_rv(store_op_for_type(inst->op_type),
                                              0, base, val_reg, off, NULL, false)))
                    return false;
                break;
            }

            case TTAC_OP_SEXT: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                /* 由于我们的物理寄存器载体在写入/截断时已保持有符号扩展，这里仍显式执行以确保通用 IR 转换正确 */
                if (!emit_sign_extend_narrow(buf, inst->src_type, rd, rs)) return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_ZEXT: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                if (inst->src_type.kind == TTAC_TYPE_I1) {
                    if (!rv_buf_emit(buf, make_rv(RV_OP_ANDI, rd, rs, 0, 1, NULL, false)))
                        return false;
                } else if (inst->src_type.kind == TTAC_TYPE_I8) {
                    if (!rv_buf_emit(buf, make_rv(RV_OP_ANDI, rd, rs, 0, 255, NULL, false)))
                        return false;
                } else {
                    if (!rv_buf_emit(buf, make_rv(RV_OP_SLLI, rd, rs, 0, 16, NULL, false)) ||
                        !rv_buf_emit(buf, make_rv(RV_OP_SRLI, rd, rd, 0, 16, NULL, false)))
                        return false;
                }
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_TRUNC: {
                /* ABI 第 4 节：i8/i16 在 32 位寄存器/4B 栈槽中统一按有符号数扩展至 32 位保存 */
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                if (!emit_sign_extend_narrow(buf, inst->op_type, rd, rs)) return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_NEG: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                if (!rv_buf_emit(buf, make_rv(RV_OP_SUB, rd, RV_ZERO, rs, 0, NULL, false)))
                    return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_NOT: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                if (!rv_buf_emit(buf, make_rv(RV_OP_XORI, rd, rs, 0, -1, NULL, false)))
                    return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_TRUTH: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                if (!rv_buf_emit(buf, make_rv(RV_OP_SNEZ, rd, rs, 0, 0, NULL, false)))
                    return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_LNOT: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs))
                    return false;
                if (!rv_buf_emit(buf, make_rv(RV_OP_SEQZ, rd, rs, 0, 0, NULL, false)))
                    return false;
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_ADD:
            case TTAC_OP_SUB:
            case TTAC_OP_MUL:
            case TTAC_OP_SDIV:
            case TTAC_OP_SREM:
            case TTAC_OP_AND:
            case TTAC_OP_OR:
            case TTAC_OP_XOR:
            case TTAC_OP_SHL:
            case TTAC_OP_ASHR:
            case TTAC_OP_LSHR: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                TtacOperand op0 = inst->operands[0];
                TtacOperand op1 = inst->operands[1];

                /* 交换律运算把常量交换到右操作数，最大化命中 RV32 I-type 12 位立即数指令 */
                if (imm_fold && op0.kind == TTAC_OPERAND_CONST && op1.kind != TTAC_OPERAND_CONST &&
                    (inst->opcode == TTAC_OP_ADD || inst->opcode == TTAC_OP_AND ||
                     inst->opcode == TTAC_OP_OR  || inst->opcode == TTAC_OP_XOR)) {
                    TtacOperand tmp = op0;
                    op0 = op1;
                    op1 = tmp;
                }

                if (imm_fold && op1.kind == TTAC_OPERAND_CONST) {
                    int32_t c = (int32_t)ttac_const_canonical_value(op1.type, op1.const_value);
                    int rs1 = RV_ZERO;
                    if (inst->opcode == TTAC_OP_SHL || inst->opcode == TTAC_OP_ASHR ||
                        inst->opcode == TTAC_OP_LSHR) {
                        RvOp sop = inst->opcode == TTAC_OP_SHL ? RV_OP_SLLI
                                 : inst->opcode == TTAC_OP_ASHR ? RV_OP_SRAI : RV_OP_SRLI;
                        if (!load_value_into_reg(buf, plan, op0, RV_T4, &rs1)) return false;
                        if (!rv_buf_emit(buf, make_rv(sop, rd, rs1, 0, c & 31, NULL, false)))
                            return false;
                        if (stats != NULL) stats->imm_folded_ops++;
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                    if (inst->opcode == TTAC_OP_ADD && fits_simm12(c)) {
                        if (!load_value_into_reg(buf, plan, op0, RV_T4, &rs1)) return false;
                        if (!rv_buf_emit(buf, make_rv(RV_OP_ADDI, rd, rs1, 0, c, NULL, false)))
                            return false;
                        if (stats != NULL) stats->imm_folded_ops++;
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                    if (inst->opcode == TTAC_OP_SUB && fits_simm12(-(int64_t)c)) {
                        if (!load_value_into_reg(buf, plan, op0, RV_T4, &rs1)) return false;
                        if (!rv_buf_emit(buf, make_rv(RV_OP_ADDI, rd, rs1, 0, -c, NULL, false)))
                            return false;
                        if (stats != NULL) stats->imm_folded_ops++;
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                    if ((inst->opcode == TTAC_OP_AND || inst->opcode == TTAC_OP_OR ||
                         inst->opcode == TTAC_OP_XOR) && fits_simm12(c)) {
                        RvOp iop = inst->opcode == TTAC_OP_AND ? RV_OP_ANDI
                                 : inst->opcode == TTAC_OP_OR  ? RV_OP_ORI : RV_OP_XORI;
                        if (!load_value_into_reg(buf, plan, op0, RV_T4, &rs1)) return false;
                        if (!rv_buf_emit(buf, make_rv(iop, rd, rs1, 0, c, NULL, false)))
                            return false;
                        if (stats != NULL) stats->imm_folded_ops++;
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                }

                {
                    int rs1 = RV_ZERO;
                    int rs2 = RV_ZERO;
                    RvOp rop = RV_OP_ADD;
                    if (!load_value_into_reg(buf, plan, op0, RV_T4, &rs1) ||
                        !load_value_into_reg(buf, plan, op1, RV_T5, &rs2))
                        return false;
                    switch (inst->opcode) {
                    case TTAC_OP_ADD:  rop = RV_OP_ADD; break;
                    case TTAC_OP_SUB:  rop = RV_OP_SUB; break;
                    case TTAC_OP_MUL:  rop = RV_OP_MUL; break;
                    case TTAC_OP_SDIV: rop = RV_OP_DIV; break;
                    case TTAC_OP_SREM: rop = RV_OP_REM; break;
                    case TTAC_OP_AND:  rop = RV_OP_AND; break;
                    case TTAC_OP_OR:   rop = RV_OP_OR;  break;
                    case TTAC_OP_XOR:  rop = RV_OP_XOR; break;
                    case TTAC_OP_SHL:  rop = RV_OP_SLL; break;
                    case TTAC_OP_ASHR: rop = RV_OP_SRA; break;
                    case TTAC_OP_LSHR: rop = RV_OP_SRL; break;
                    default: break;
                    }
                    if (!rv_buf_emit(buf, make_rv(rop, rd, rs1, rs2, 0, NULL, false)))
                        return false;
                    if (!commit_dest_reg(buf, rd, spill)) return false;
                }
                break;
            }

            case TTAC_OP_ICMP: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int rs1 = RV_ZERO;
                int rs2 = RV_ZERO;

                /* 若紧随其后的唯一使用者是同一基本块的终结指令 br，可在 br 处直接融合条件跳转！ */
                if (imm_fold && inst->next != NULL && inst->next == blk->last_inst &&
                    inst->next->opcode == TTAC_OP_BR &&
                    inst->next->operands[0].kind == TTAC_OPERAND_TEMP &&
                    strcmp(inst->next->operands[0].name, inst->result.name) == 0) {
                    int v = find_value_loc_index(plan, inst->result.name);
                    if (v >= 0 && plan->values[v].total_uses == 1) {
                        /* 在下方 TTAC_OP_BR 中直接融合为单条硬件条件分支指令！ */
                        break;
                    }
                }

                if (imm_fold && inst->cmp_pred == TTAC_CMP_SLT &&
                    inst->operands[1].kind == TTAC_OPERAND_CONST) {
                    int32_t c = (int32_t)ttac_const_canonical_value(inst->operands[1].type,
                                                                    inst->operands[1].const_value);
                    if (fits_simm12(c)) {
                        if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs1))
                            return false;
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SLTI, rd, rs1, 0, c, NULL, false)))
                            return false;
                        if (stats != NULL) stats->imm_folded_ops++;
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                }

                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &rs1) ||
                    !load_value_into_reg(buf, plan, inst->operands[1], RV_T5, &rs2))
                    return false;

                switch (inst->cmp_pred) {
                case TTAC_CMP_EQ:
                    if (rs2 == RV_ZERO) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SEQZ, rd, rs1, 0, 0, NULL, false)))
                            return false;
                    } else {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SUB, rd, rs1, rs2, 0, NULL, false)) ||
                            !rv_buf_emit(buf, make_rv(RV_OP_SEQZ, rd, rd, 0, 0, NULL, false)))
                            return false;
                    }
                    break;
                case TTAC_CMP_NE:
                    if (rs2 == RV_ZERO) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SNEZ, rd, rs1, 0, 0, NULL, false)))
                            return false;
                    } else {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SUB, rd, rs1, rs2, 0, NULL, false)) ||
                            !rv_buf_emit(buf, make_rv(RV_OP_SNEZ, rd, rd, 0, 0, NULL, false)))
                            return false;
                    }
                    break;
                case TTAC_CMP_SLT:
                    if (!rv_buf_emit(buf, make_rv(RV_OP_SLT, rd, rs1, rs2, 0, NULL, false)))
                        return false;
                    break;
                case TTAC_CMP_SGT:
                    if (!rv_buf_emit(buf, make_rv(RV_OP_SLT, rd, rs2, rs1, 0, NULL, false)))
                        return false;
                    break;
                case TTAC_CMP_SLE:
                    if (!rv_buf_emit(buf, make_rv(RV_OP_SLT, rd, rs2, rs1, 0, NULL, false)) ||
                        !rv_buf_emit(buf, make_rv(RV_OP_XORI, rd, rd, 0, 1, NULL, false)))
                        return false;
                    break;
                case TTAC_CMP_SGE:
                    if (!rv_buf_emit(buf, make_rv(RV_OP_SLT, rd, rs1, rs2, 0, NULL, false)) ||
                        !rv_buf_emit(buf, make_rv(RV_OP_XORI, rd, rd, 0, 1, NULL, false)))
                        return false;
                    break;
                }
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_ARRAYDECAY: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int base = RV_ZERO;
                int32_t off = 0;
                if (!resolve_address_base_offset(buf, mod_layout, plan, bopt,
                                                 inst->operands[0], RV_T6,
                                                 &base, &off, stats))
                    return false;
                if (off == 0) {
                    if (rd != base &&
                        !rv_buf_emit(buf, make_rv(RV_OP_MV, rd, base, 0, 0, NULL, false)))
                        return false;
                } else if (!rv_buf_emit(buf, make_rv(RV_OP_ADDI, rd, base, 0, off, NULL, false))) {
                    return false;
                }
                if (!commit_dest_reg(buf, rd, spill)) return false;
                break;
            }

            case TTAC_OP_INDEXADDR: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                int base = RV_ZERO;
                int32_t off = 0;
                uint64_t elem_sz = ttac_type_byte_size(inst->op_type);
                int shift = elem_sz == 4 ? 2 : (elem_sz == 2 ? 1 : 0);

                if (imm_fold && inst->operands[1].kind == TTAC_OPERAND_CONST) {
                    int64_t idx_val = ttac_const_canonical_value(
                        inst->operands[1].type, inst->operands[1].const_value);
                    int64_t total_off;
                    if (!resolve_address_base_offset(buf, mod_layout, plan, bopt,
                                                     inst->operands[0], RV_T6,
                                                     &base, &off, stats))
                        return false;
                    total_off = (int64_t)off + idx_val * (int64_t)elem_sz;
                    if (total_off == 0) {
                        if (rd != base &&
                            !rv_buf_emit(buf, make_rv(RV_OP_MV, rd, base, 0, 0, NULL, false)))
                            return false;
                    } else if (fits_simm12(total_off)) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_ADDI, rd, base, 0,
                                                      (int32_t)total_off, NULL, false)))
                            return false;
                    } else {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_LI, RV_T5, 0, 0,
                                                      (int32_t)total_off, NULL, false)) ||
                            !rv_buf_emit(buf, make_rv(RV_OP_ADD, rd, base, RV_T5, 0, NULL, false)))
                            return false;
                    }
                    if (stats != NULL) stats->imm_folded_ops++;
                    if (!commit_dest_reg(buf, rd, spill)) return false;
                    break;
                }

                {
                    int idx_reg = RV_ZERO;
                    int scaled_reg = RV_T5;
                    /* 先装载并移位下标操作数（使用 RV_T4/RV_T5），再解析基址进 RV_T6，彻底隔离 t6 生命周期 */
                    if (!load_value_into_reg(buf, plan, inst->operands[1], RV_T4, &idx_reg))
                        return false;
                    if (shift > 0) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SLLI, scaled_reg, idx_reg, 0,
                                                      shift, NULL, false)))
                            return false;
                    } else {
                        scaled_reg = idx_reg;
                    }
                    if (!resolve_address_base_offset(buf, mod_layout, plan, bopt,
                                                     inst->operands[0], RV_T6,
                                                     &base, &off, stats))
                        return false;
                    if (off != 0) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_ADDI, RV_T6, base, 0, off, NULL, false)))
                            return false;
                        base = RV_T6;
                    }
                    if (!rv_buf_emit(buf, make_rv(RV_OP_ADD, rd, base, scaled_reg, 0, NULL, false)))
                        return false;
                    if (!commit_dest_reg(buf, rd, spill)) return false;
                }
                break;
            }

            case TTAC_OP_PARAM:
                if (pending_count >= sizeof(pending_params) / sizeof(pending_params[0]))
                    return false;
                pending_params[pending_count++] = inst;
                break;

            case TTAC_OP_CALL: {
                size_t argc = pending_count;
                size_t stack_args = argc > 8 ? (argc - 8) : 0;
                int32_t out_bytes = (int32_t)(stack_args * 4u);
                size_t k;

                /* 1. 先装载第 9 个及以后的栈上参数到临时 outgoing area（此时 sp 尚未移动或先用原始偏移装载再压栈） */
                if (out_bytes > 0) {
                    /* 先移动 sp 建立 outgoing area，对原 sp 相对栈槽访问自动加上 out_bytes 补偿！ */
                    if (!emit_sp_adjust(buf, -out_bytes)) return false;
                    for (k = 8; k < argc; k++) {
                        TtacOperand arg = pending_params[k]->operands[0];
                        int val_reg = RV_T4;
                        if (arg.kind == TTAC_OPERAND_CONST) {
                            int32_t c = (int32_t)ttac_const_canonical_value(arg.type, arg.const_value);
                            if (c == 0) val_reg = RV_ZERO;
                            else if (!rv_buf_emit(buf, make_rv(RV_OP_LI, RV_T4, 0, 0, c, NULL, false)))
                                return false;
                        } else {
                            int v = find_value_loc_index(plan, arg.name);
                            if (v < 0) return false;
                            if (plan->values[v].reg >= 0) {
                                val_reg = plan->values[v].reg;
                            } else {
                                if (!emit_mem_sp(buf, RV_OP_LW, RV_T4,
                                                 plan->values[v].sp_offset + out_bytes))
                                    return false;
                            }
                        }
                        if (!emit_mem_sp(buf, RV_OP_SW, val_reg, (int32_t)((k - 8) * 4u)))
                            return false;
                    }
                }

                /* 2. 装载前 8 个参数到 a0..a7：先对来自 a0..a7 的寄存器实参做有向图破环并行置换，
                 *    再装入常量、s/t 寄存器与栈槽实参，保证任意置换环与扇出均零覆盖。
                 */
                {
                    size_t reg_argc = argc < 8 ? argc : 8;
                    int src_regs[8];
                    bool done_a[8];
                    for (k = 0; k < reg_argc; k++) {
                        TtacOperand arg = pending_params[k]->operands[0];
                        src_regs[k] = -1;
                        done_a[k] = true;
                        if (arg.kind == TTAC_OPERAND_TEMP || arg.kind == TTAC_OPERAND_PARAM) {
                            int v = find_value_loc_index(plan, arg.name);
                            if (v >= 0 && plan->values[v].reg >= RV_A0 &&
                                plan->values[v].reg <= RV_A7) {
                                src_regs[k] = plan->values[v].reg;
                                if (src_regs[k] != RV_A0 + (int)k) done_a[k] = false;
                            }
                        }
                    }
                    for (;;) {
                        bool progressed = false;
                        size_t rem = 0;
                        size_t cycle_head = 0;
                        for (k = 0; k < reg_argc; k++) {
                            int target_a = RV_A0 + (int)k;
                            bool blocked = false;
                            size_t j;
                            if (done_a[k]) continue;
                            for (j = 0; j < reg_argc; j++) {
                                if (!done_a[j] && src_regs[j] == target_a) {
                                    blocked = true;
                                    break;
                                }
                            }
                            if (!blocked) {
                                if (!rv_buf_emit(buf, make_rv(RV_OP_MV, target_a,
                                                              src_regs[k], 0, 0, NULL, false)))
                                    return false;
                                done_a[k] = true;
                                progressed = true;
                            }
                        }
                        if (progressed) continue;
                        for (k = 0; k < reg_argc; k++) {
                            if (!done_a[k]) {
                                if (rem == 0) cycle_head = k;
                                rem++;
                            }
                        }
                        if (rem == 0) break;
                        /* 存在纯置换环：借用单个 RV_T4 暂存环首目标寄存器，立即破环 */
                        {
                            int saved_a = RV_A0 + (int)cycle_head;
                            size_t j;
                            if (!rv_buf_emit(buf, make_rv(RV_OP_MV, RV_T4,
                                                          saved_a, 0, 0, NULL, false)))
                                return false;
                            for (j = 0; j < reg_argc; j++) {
                                if (!done_a[j] && src_regs[j] == saved_a) {
                                    src_regs[j] = RV_T4;
                                }
                            }
                        }
                    }
                    for (k = 0; k < reg_argc; k++) {
                        TtacOperand arg = pending_params[k]->operands[0];
                        int target_a = RV_A0 + (int)k;
                        if (src_regs[k] >= 0) continue; /* 已在上方并行置换阶段落位 */
                        if (arg.kind == TTAC_OPERAND_CONST) {
                            int32_t c = (int32_t)ttac_const_canonical_value(arg.type, arg.const_value);
                            if (!rv_buf_emit(buf, make_rv(RV_OP_LI, target_a, 0, 0, c, NULL, false)))
                                return false;
                        } else {
                            int v = find_value_loc_index(plan, arg.name);
                            if (v < 0) return false;
                            if (plan->values[v].reg >= 0) {
                                if (plan->values[v].reg != target_a &&
                                    !rv_buf_emit(buf, make_rv(RV_OP_MV, target_a,
                                                              plan->values[v].reg, 0, 0, NULL, false)))
                                    return false;
                            } else {
                                if (!emit_mem_sp(buf, RV_OP_LW, target_a,
                                                 plan->values[v].sp_offset + out_bytes))
                                    return false;
                            }
                        }
                    }
                }

                /* 3. 发出函数调用并立即回收 outgoing area */
                if (!rv_buf_emit(buf, make_rv(RV_OP_CALL, 0, 0, 0, 0,
                                              inst->operands[0].name, false)))
                    return false;
                if (out_bytes > 0 && !emit_sp_adjust(buf, out_bytes))
                    return false;

                /* 4. 保存 a0 返回值 */
                if (inst->result.kind == TTAC_OPERAND_TEMP) {
                    int spill = -1;
                    int rd = prepare_dest_reg(plan, inst->result, &spill);
                    if (rd != RV_A0 && rd != RV_ZERO &&
                        !rv_buf_emit(buf, make_rv(RV_OP_MV, rd, RV_A0, 0, 0, NULL, false)))
                        return false;
                    if (!commit_dest_reg(buf, rd, spill)) return false;
                }
                pending_count = 0;
                break;
            }

            case TTAC_OP_VOLATILE_LOAD16: {
                int spill = -1;
                int rd = prepare_dest_reg(plan, inst->result, &spill);
                if (imm_fold && inst->operands[0].kind == TTAC_OPERAND_CONST) {
                    int64_t addr = ttac_const_canonical_value(
                        inst->operands[0].type, inst->operands[0].const_value);
                    if (fits_simm12(addr)) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_LHU, rd, RV_ZERO, 0,
                                                      (int32_t)addr, NULL, true)))
                            return false;
                        if (stats != NULL) stats->direct_mmio_ops++;
                        if (!commit_dest_reg(buf, rd, spill)) return false;
                        break;
                    }
                }
                {
                    int addr_reg = RV_ZERO;
                    if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T6, &addr_reg))
                        return false;
                    if (!rv_buf_emit(buf, make_rv(RV_OP_LHU, rd, addr_reg, 0, 0, NULL, true)))
                        return false;
                    if (!commit_dest_reg(buf, rd, spill)) return false;
                }
                break;
            }

            case TTAC_OP_VOLATILE_STORE16: {
                int val_reg = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[1], RV_T4, &val_reg))
                    return false;
                if (imm_fold && inst->operands[0].kind == TTAC_OPERAND_CONST) {
                    int64_t addr = ttac_const_canonical_value(
                        inst->operands[0].type, inst->operands[0].const_value);
                    if (fits_simm12(addr)) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_SH, 0, RV_ZERO, val_reg,
                                                      (int32_t)addr, NULL, true)))
                            return false;
                        if (stats != NULL) stats->direct_mmio_ops++;
                        break;
                    }
                }
                {
                    int addr_reg = RV_ZERO;
                    if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T6, &addr_reg))
                        return false;
                    if (!rv_buf_emit(buf, make_rv(RV_OP_SH, 0, addr_reg, val_reg, 0, NULL, true)))
                        return false;
                }
                break;
            }

            case TTAC_OP_BR: {
                char t_lbl[128];
                char f_lbl[128];
                bool next_is_true = (blk->next != NULL &&
                                     strcmp(inst->operands[1].name, blk->next->label) == 0);
                bool next_is_false = (blk->next != NULL &&
                                      strcmp(inst->operands[2].name, blk->next->label) == 0);
                format_block_asm_label(t_lbl, sizeof(t_lbl), fn->name, inst->operands[1].name);
                format_block_asm_label(f_lbl, sizeof(f_lbl), fn->name, inst->operands[2].name);

                /* 融合紧邻的单次使用 icmp + br 为单条 RV32 条件分支指令（当 t_lbl 为顺序落入块时自动取反谓词省去 j）！ */
                if (imm_fold && inst->prev != NULL && inst->prev->opcode == TTAC_OP_ICMP &&
                    inst->operands[0].kind == TTAC_OPERAND_TEMP &&
                    strcmp(inst->operands[0].name, inst->prev->result.name) == 0) {
                    int v = find_value_loc_index(plan, inst->prev->result.name);
                    if (v >= 0 && plan->values[v].total_uses == 1) {
                        const TtacInst *cmp = inst->prev;
                        int rs1 = RV_ZERO;
                        int rs2 = RV_ZERO;
                        RvOp bop = RV_OP_BEQ;
                        int b1 = 0, b2 = 0;
                        if (!load_value_into_reg(buf, plan, cmp->operands[0], RV_T4, &rs1) ||
                            !load_value_into_reg(buf, plan, cmp->operands[1], RV_T5, &rs2))
                            return false;
                        switch (cmp->cmp_pred) {
                        case TTAC_CMP_EQ:  bop = RV_OP_BEQ; b1 = rs1; b2 = rs2; break;
                        case TTAC_CMP_NE:  bop = RV_OP_BNE; b1 = rs1; b2 = rs2; break;
                        case TTAC_CMP_SLT: bop = RV_OP_BLT; b1 = rs1; b2 = rs2; break;
                        case TTAC_CMP_SGE: bop = RV_OP_BGE; b1 = rs1; b2 = rs2; break;
                        case TTAC_CMP_SGT: bop = RV_OP_BLT; b1 = rs2; b2 = rs1; break;
                        case TTAC_CMP_SLE: bop = RV_OP_BGE; b1 = rs2; b2 = rs1; break;
                        }
                        if (next_is_true && !next_is_false) {
                            RvOp inv_bop = (bop == RV_OP_BEQ) ? RV_OP_BNE
                                         : (bop == RV_OP_BNE) ? RV_OP_BEQ
                                         : (bop == RV_OP_BLT) ? RV_OP_BGE : RV_OP_BLT;
                            if (!rv_buf_emit(buf, make_rv(inv_bop, 0, b1, b2, 0, f_lbl, false)))
                                return false;
                        } else {
                            if (!rv_buf_emit(buf, make_rv(bop, 0, b1, b2, 0, t_lbl, false)))
                                return false;
                            if (!next_is_false &&
                                !rv_buf_emit(buf, make_rv(RV_OP_J, 0, 0, 0, 0, f_lbl, false)))
                                return false;
                        }
                        if (stats != NULL) stats->imm_folded_ops++;
                        break;
                    }
                }

                {
                    int cond_reg = RV_ZERO;
                    if (!load_value_into_reg(buf, plan, inst->operands[0], RV_T4, &cond_reg))
                        return false;
                    if (imm_fold && next_is_true && !next_is_false) {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_BEQ, 0, cond_reg, RV_ZERO, 0, f_lbl, false)))
                            return false;
                    } else {
                        if (!rv_buf_emit(buf, make_rv(RV_OP_BNE, 0, cond_reg, RV_ZERO, 0, t_lbl, false)))
                            return false;
                        if (!(imm_fold && next_is_false) &&
                            !rv_buf_emit(buf, make_rv(RV_OP_J, 0, 0, 0, 0, f_lbl, false)))
                            return false;
                    }
                }
                break;
            }

            case TTAC_OP_JMP: {
                char dst_lbl[128];
                format_block_asm_label(dst_lbl, sizeof(dst_lbl), fn->name, inst->operands[0].name);
                if (!rv_buf_emit(buf, make_rv(RV_OP_J, 0, 0, 0, 0, dst_lbl, false)))
                    return false;
                break;
            }

            case TTAC_OP_RET: {
                int val_reg = RV_ZERO;
                if (!load_value_into_reg(buf, plan, inst->operands[0], RV_A0, &val_reg))
                    return false;
                if (val_reg != RV_A0 &&
                    !rv_buf_emit(buf, make_rv(RV_OP_MV, RV_A0, val_reg, 0, 0, NULL, false)))
                    return false;
                if (fn->return_type.kind == TTAC_TYPE_I8 || fn->return_type.kind == TTAC_TYPE_I16) {
                    if (!emit_sign_extend_narrow(buf, fn->return_type, RV_A0, RV_A0))
                        return false;
                }
                if (!emit_epilogue_and_ret(buf, plan)) return false;
                break;
            }

            case TTAC_OP_RETVOID:
                if (!emit_epilogue_and_ret(buf, plan)) return false;
                break;
            }
        }

        /* 块内 Load-Use 指令调度 */
        if ((bopt & MINISYS_BOPT_SCHED) != 0) {
            size_t moved = schedule_load_use_block(buf);
            if (stats != NULL) stats->load_use_scheduled += moved;
        }
        if (stats != NULL) {
            stats->total_rv_instructions += buf->count;
        }
    }

    if (stats != NULL) stats->functions_emitted++;
    return true;
}

/* ---------- 输出打印（结构化机器视图 / 独立汇编 / 含 BIOS Trap 包装的完整系统汇编） ---------- */
static bool module_has_defined_function(const TtacModule *module, const char *name)
{
    const TtacFunction *fn;
    for (fn = module->functions; fn != NULL; fn = fn->next) {
        if (fn->is_definition && strcmp(fn->name, name) == 0) return true;
    }
    return false;
}

static bool print_system_startup_and_trap(FILE *stream, const TtacModule *module,
                                          const ModuleLayout *mod_layout,
                                          const MinisysMemoryMap *map)
{
    bool has_isr0 = module_has_defined_function(module, "interruptServer0");
    bool has_isr1 = module_has_defined_function(module, "interruptServer1");
    bool use_bios_dmem = (map->data_base >= 0x20u);
    uint32_t mie_mask = (has_isr0 ? 0x080u : 0u) | (has_isr1 ? 0x800u : 0u);
    uint32_t aligned_data = (mod_layout->total_data_bytes + 3u) & ~UINT32_C(3);
    size_t i;

    /* 1. 0x0000_0000 复位启动跳板：关中断 -> 设栈顶 sp -> 设异常向量 mtvec -> 跳入 _bios_boot */
    if (fprintf(stream,
                "# ============================================================================\n"
                "# Minisys-RV Formal BIOS v1.0 (Boot + Hardware POST + M-Mode Trap Dispatcher)\n"
                "# ============================================================================\n"
                "    .text 0x%08" PRIX32 "\n"
                "    .globl _start\n"
                "_start:\n"
                "    csrrci zero, mstatus, 8\n"
                "    csrrw  zero, mie, zero\n"
                "    li     sp, 0x%08" PRIX32 "\n"
                "    li     t0, 0x%08" PRIX32 "\n"
                "    csrrw  zero, mtvec, t0\n"
                "    j      _bios_boot\n\n"
                "    .org   0x%08" PRIX32 "\n"
                "_trap_entry:\n"
                "    addi   sp, sp, -64\n"
                "    sw     ra, 60(sp)\n"
                "    sw     t0, 56(sp)\n"
                "    sw     t1, 52(sp)\n"
                "    sw     t2, 48(sp)\n"
                "    sw     t3, 44(sp)\n"
                "    sw     t4, 40(sp)\n"
                "    sw     t5, 36(sp)\n"
                "    sw     t6, 32(sp)\n"
                "    sw     a0, 28(sp)\n"
                "    sw     a1, 24(sp)\n"
                "    sw     a2, 20(sp)\n"
                "    sw     a3, 16(sp)\n"
                "    sw     a4, 12(sp)\n"
                "    sw     a5, 8(sp)\n"
                "    sw     a6, 4(sp)\n"
                "    sw     a7, 0(sp)\n"
                "    csrrs  t0, mcause, zero\n"
                "    bge    t0, zero, _trap_sync_exc\n",
                map->text_base, map->initial_sp, map->trap_vector,
                map->trap_vector - map->text_base) < 0)
        return false;

    /* 2. 异步中断分发：0x80000007 -> interruptServer0；0x8000000B -> interruptServer1 */
    if (fputs("    li     t1, -2147483641\n" /* 0x80000007: Machine Timer Interrupt (PIC Ch0) */
              "    bne    t0, t1, _trap_chk_ext\n", stream) < 0)
        return false;
    if (use_bios_dmem) {
        if (fputs("    lw     t2, 20(zero)\n"
                  "    addi   t2, t2, 1\n"
                  "    sw     t2, 20(zero)\n", stream) < 0)
            return false;
    }
    if (has_isr0) {
        if (fputs("    call   interruptServer0\n"
                  "    j      _trap_restore\n", stream) < 0)
            return false;
    } else {
        /* 未定义 interruptServer0 时安全读清定时器状态并屏蔽失控中断 */
        if (fputs("    lhu    t2, -992(zero)\n"
                  "    lhu    t2, -990(zero)\n"
                  "    j      _trap_restore\n", stream) < 0)
            return false;
    }

    if (fputs("_trap_chk_ext:\n"
              "    li     t1, -2147483637\n" /* 0x8000000B: Machine External Interrupt (PIC Ch1) */
              "    bne    t0, t1, _trap_restore\n", stream) < 0)
        return false;
    if (use_bios_dmem) {
        if (fputs("    lw     t2, 24(zero)\n"
                  "    addi   t2, t2, 1\n"
                  "    sw     t2, 24(zero)\n", stream) < 0)
            return false;
    }
    if (has_isr1) {
        if (fputs("    call   interruptServer1\n"
                  "    j      _trap_restore\n", stream) < 0)
            return false;
    } else {
        if (fputs("    sh     zero, -894(zero)\n"
                  "    li     t2, 31\n"
                  "    sh     t2, -890(zero)\n"
                  "    j      _trap_restore\n", stream) < 0)
            return false;
    }

    /* 3. 同步异常硬件诊断：记录 mcause/mepc/mtval，数码管显示 E00X.<PC>，点亮红灯告警 */
    if (fputs("_trap_sync_exc:\n"
              "    csrrs  t1, mepc, zero\n"
              "    csrrs  t2, mtval, zero\n"
              "    sh     zero, -972(zero)\n"
              "    sh     zero, -894(zero)\n"
              "    li     t3, 255\n"
              "    sh     t3, -926(zero)\n"
              "    li     t3, 65296\n"
              "    sh     t3, -1020(zero)\n"
              "    andi   t4, t0, 255\n"
              "    li     t3, 57344\n"
              "    or     t4, t4, t3\n"
              "    sh     t4, -1022(zero)\n"
              "    sh     t1, -1024(zero)\n", stream) < 0)
        return false;
    if (use_bios_dmem) {
        if (fputs("    sw     t0, 8(zero)\n"
                  "    sw     t1, 12(zero)\n"
                  "    sw     t2, 16(zero)\n"
                  "    andi   t4, t0, 255\n"
                  "    li     t3, -100565504\n" /* 0xFA017E00 */
                  "    or     t4, t4, t3\n"
                  "    sw     t4, 0(zero)\n", stream) < 0)
            return false;
    }
    if (fputs("    li     a0, 33\n" /* '!' */
              "    jal    t5, _bios_putc\n"
              "_trap_exc_spin:\n"
              "    j      _trap_exc_spin\n"
              "_trap_restore:\n"
              "    lw     a7, 0(sp)\n"
              "    lw     a6, 4(sp)\n"
              "    lw     a5, 8(sp)\n"
              "    lw     a4, 12(sp)\n"
              "    lw     a3, 16(sp)\n"
              "    lw     a2, 20(sp)\n"
              "    lw     a1, 24(sp)\n"
              "    lw     a0, 28(sp)\n"
              "    lw     t6, 32(sp)\n"
              "    lw     t5, 36(sp)\n"
              "    lw     t4, 40(sp)\n"
              "    lw     t3, 44(sp)\n"
              "    lw     t2, 48(sp)\n"
              "    lw     t1, 52(sp)\n"
              "    lw     t0, 56(sp)\n"
              "    lw     ra, 60(sp)\n"
              "    addi   sp, sp, 64\n"
              "    mret\n\n", stream) < 0)
        return false;

    /* 4. BIOS 主初始化与开机硬件回环自检（POST） */
    if (fputs("_bios_putc:\n"
              "    lhu    t4, -958(zero)\n"
              "    andi   t4, t4, 2\n"
              "    beqz   t4, _bios_putc\n"
              "    sh     a0, -960(zero)\n"
              "    jr     t5\n\n"
              "_bios_boot:\n"
              "    # 4.1 采样看门狗复位标志并安全复位全套外设控制器\n"
              "    lhu    t0, -942(zero)\n"
              "    srli   s0, t0, 1\n"
              "    andi   s0, s0, 1\n"
              "    li     t0, 2\n"
              "    sh     t0, -942(zero)\n"
              "    sh     zero, -972(zero)\n"
              "    sh     zero, -894(zero)\n"
              "    li     t0, 28\n"
              "    sh     t0, -892(zero)\n"
              "    li     t0, 31\n"
              "    sh     t0, -890(zero)\n"
              "    sh     zero, -992(zero)\n"
              "    sh     zero, -990(zero)\n"
              "    lhu    t0, -992(zero)\n"
              "    lhu    t0, -990(zero)\n"
              "    lhu    t0, -1008(zero)\n"
              "    lhu    t0, -960(zero)\n", stream) < 0)
        return false;

    if (use_bios_dmem) {
        if (fputs("    li     t0, 1112100691\n" /* 0x42494F53 = \"BIOS\" */
                  "    sw     t0, 0(zero)\n"
                  "    sw     s0, 4(zero)\n"
                  "    sw     zero, 8(zero)\n"
                  "    sw     zero, 12(zero)\n"
                  "    sw     zero, 16(zero)\n"
                  "    sw     zero, 20(zero)\n"
                  "    sw     zero, 24(zero)\n", stream) < 0)
            return false;
    }

    if (fputs("    # 4.2 开机硬件回环自检（POST：数码管 / 24位LED / PWM周期 / PIC路由）\n"
              "    li     t3, 0\n"
              "    li     t1, 65296\n"
              "    sh     t1, -1020(zero)\n"
              "    li     t1, 45317\n"
              "    sh     t1, -1022(zero)\n"
              "    li     t2, 256\n"
              "    sh     t2, -1024(zero)\n"
              "    lhu    t0, -1022(zero)\n"
              "    beq    t0, t1, _post_led\n"
              "    ori    t3, t3, 1\n"
              "_post_led:\n"
              "    li     t1, 42330\n"
              "    sh     t1, -928(zero)\n"
              "    li     t2, 90\n"
              "    sh     t2, -926(zero)\n"
              "    lhu    t0, -928(zero)\n"
              "    bne    t0, t1, _post_led_err\n"
              "    lhu    t0, -926(zero)\n"
              "    beq    t0, t2, _post_led_clr\n"
              "_post_led_err:\n"
              "    ori    t3, t3, 2\n"
              "_post_led_clr:\n"
              "    sh     zero, -928(zero)\n"
              "    sh     zero, -926(zero)\n"
              "    li     t1, 49999\n"
              "    sh     t1, -976(zero)\n"
              "    lhu    t0, -976(zero)\n"
              "    beq    t0, t1, _post_pic\n"
              "    ori    t3, t3, 4\n"
              "_post_pic:\n"
              "    li     t1, 28\n"
              "    lhu    t0, -892(zero)\n"
              "    beq    t0, t1, _post_check\n"
              "    ori    t3, t3, 8\n"
              "_post_check:\n"
              "    beqz   t3, _post_pass\n", stream) < 0)
        return false;

    if (use_bios_dmem) {
        if (fputs("    li     t0, -2147483648\n"
                  "    or     t0, t0, t3\n"
                  "    sw     t0, 28(zero)\n", stream) < 0)
            return false;
    }
    if (fputs("    li     t0, 255\n"
              "    sh     t0, -926(zero)\n"
              "    li     t0, 60333\n" /* 0xEBAD */
              "    sh     t0, -1022(zero)\n"
              "    sh     t3, -1024(zero)\n"
              "_post_fail_spin:\n"
              "    j      _post_fail_spin\n"
              "_post_pass:\n", stream) < 0)
        return false;

    if (use_bios_dmem) {
        if (fputs("    li     t0, 1\n"
                  "    sw     t0, 28(zero)\n", stream) < 0)
            return false;
    }

    /* 4.3 发送精简串口开机自检标识 "BIOS:OK\r\n"（看门狗复位时输出 "BIOS:WD\r\n"） */
    if (fputs("    li     a0, 66\n"  /* 'B' */
              "    jal    t5, _bios_putc\n"
              "    li     a0, 73\n"  /* 'I' */
              "    jal    t5, _bios_putc\n"
              "    li     a0, 79\n"  /* 'O' */
              "    jal    t5, _bios_putc\n"
              "    li     a0, 83\n"  /* 'S' */
              "    jal    t5, _bios_putc\n"
              "    li     a0, 58\n"  /* ':' */
              "    jal    t5, _bios_putc\n"
              "    beqz   s0, _bios_msg_ok\n"
              "    li     a0, 87\n"  /* 'W' */
              "    jal    t5, _bios_putc\n"
              "    li     a0, 68\n"  /* 'D' */
              "    jal    t5, _bios_putc\n"
              "    j      _bios_msg_crlf\n"
              "_bios_msg_ok:\n"
              "    li     a0, 79\n"  /* 'O' */
              "    jal    t5, _bios_putc\n"
              "    li     a0, 75\n"  /* 'K' */
              "    jal    t5, _bios_putc\n"
              "_bios_msg_crlf:\n"
              "    li     a0, 13\n"
              "    jal    t5, _bios_putc\n"
              "    li     a0, 10\n"
              "    jal    t5, _bios_putc\n", stream) < 0)
        return false;

    /* 4.4 C 运行时全局区确定性清零与常量初值装载（确保 S6 硬复位/WDT 复位后全局变量完全还原） */
    if (aligned_data > 0) {
        if (fprintf(stream,
                    "    li     t0, 0x%08" PRIX32 "\n"
                    "    li     t1, 0x%08" PRIX32 "\n"
                    "_bios_zero_data:\n"
                    "    bgeu   t0, t1, _bios_init_consts\n"
                    "    sw     zero, 0(t0)\n"
                    "    addi   t0, t0, 4\n"
                    "    j      _bios_zero_data\n"
                    "_bios_init_consts:\n",
                    mod_layout->data_base,
                    mod_layout->data_base + aligned_data) < 0)
            return false;

        for (i = 0; i < mod_layout->global_count; i++) {
            const GlobalSymbolLayout *gl = &mod_layout->globals[i];
            int32_t c;
            const char *sop;
            if (gl->global->init_kind != TTAC_GLOBAL_INIT_CONST) continue;
            c = (int32_t)ttac_const_bits(gl->global->type,
                                         gl->global->init_const.const_value);
            if (c == 0) continue;
            sop = gl->byte_size == 1 ? "sb" : (gl->byte_size == 2 ? "sh" : "sw");
            if (gl->address <= 2047u) {
                if (fprintf(stream,
                            "    li     t0, %" PRId32 "\n"
                            "    %s     t0, %" PRIu32 "(zero)\n",
                            c, sop, gl->address) < 0)
                    return false;
            } else {
                if (fprintf(stream,
                            "    li     t0, %" PRId32 "\n"
                            "    la     t1, %s\n"
                            "    %s     t0, 0(t1)\n",
                            c, gl->asm_label, sop) < 0)
                    return false;
            }
        }
    }

    /* 4.5 按需开启 M-Mode 中断屏蔽位与全局 MIE，调用用户 main */
    if (mie_mask != 0) {
        if (fprintf(stream,
                    "    li     t0, 0x%08" PRIX32 "\n"
                    "    csrrw  zero, mie, t0\n"
                    "    csrrsi zero, mstatus, 8\n",
                    mie_mask) < 0)
            return false;
    }

    return fputs("    li     s0, 0\n"
                 "    call   main\n"
                 "_halt:\n"
                 "    csrrci zero, mstatus, 8\n"
                 "    sh     zero, -972(zero)\n"
                 "_halt_spin:\n"
                 "    j      _halt_spin\n\n", stream) >= 0;
}

static bool print_function_assembly(FILE *stream, const FunctionCodegenPlan *plan)
{
    const TtacBlock *blk;
    size_t b_idx = 0;

    if (fprintf(stream, "    .globl %s\n%s:\n", plan->func->name, plan->func->name) < 0)
        return false;

    for (blk = plan->func->blocks; blk != NULL; blk = blk->next, b_idx++) {
        char lbl[128];
        const RvBlockBuf *buf = &plan->block_bufs[b_idx];
        size_t i;
        format_block_asm_label(lbl, sizeof(lbl), plan->func->name, blk->label);
        if (fprintf(stream, "%s:\n", lbl) < 0) return false;
        for (i = 0; i < buf->count; i++) {
            /* 相邻顺序落入优化：若块末无条件跳转到紧邻的下一个基本块标签，可直接省去冗余 j */
            if (i + 1 == buf->count && buf->insts[i].op == RV_OP_J && blk->next != NULL) {
                char next_lbl[128];
                format_block_asm_label(next_lbl, sizeof(next_lbl),
                                       plan->func->name, blk->next->label);
                if (strcmp(buf->insts[i].target, next_lbl) == 0) continue;
            }
            if (!print_rv_inst(stream, &buf->insts[i])) return false;
        }
    }
    return fputc('\n', stream) != EOF;
}

static bool print_data_section(FILE *stream, const ModuleLayout *layout)
{
    size_t i;
    uint32_t emitted = 0;
    if (fprintf(stream, "    .data 0x%08" PRIX32 "\n", layout->data_base) < 0)
        return false;
    for (i = 0; i < layout->global_count; i++) {
        const GlobalSymbolLayout *gl = &layout->globals[i];
        if (gl->offset > emitted) {
            if (fprintf(stream, "    .space %" PRIu32 "\n", gl->offset - emitted) < 0)
                return false;
            emitted = gl->offset;
        }
        if (fprintf(stream, "%s:\n", gl->asm_label) < 0) return false;
        if (gl->global->init_kind == TTAC_GLOBAL_INIT_CONST) {
            int32_t c = (int32_t)ttac_const_bits(gl->global->type,
                                                 gl->global->init_const.const_value);
            const char *dir = gl->byte_size == 1 ? ".byte"
                            : (gl->byte_size == 2 ? ".half" : ".word");
            if (fprintf(stream, "    %s %" PRId32 "\n", dir, c) < 0) return false;
        } else {
            if (fprintf(stream, "    .space %" PRIu32 "\n", gl->byte_size) < 0)
                return false;
        }
        emitted += gl->byte_size;
    }
    if (layout->total_data_bytes > emitted) {
        if (fprintf(stream, "    .space %" PRIu32 "\n", layout->total_data_bytes - emitted) < 0)
            return false;
    }
    return true;
}

static bool emit_module_common(FILE *stream, const TtacModule *module,
                               const MinisysMemoryMap *map, bool is_system,
                               bool structured_dump, unsigned bopt,
                               MinisysCodegenStats *stats_out)
{
    TtacValidationResult validation;
    ModuleLayout mod_layout;
    MinisysCodegenStats local_stats;
    const TtacFunction *fn;
    uint64_t max_data_end;

    memset(&local_stats, 0, sizeof(local_stats));
    if (stats_out != NULL) *stats_out = local_stats;
    if (stream == NULL || module == NULL || map == NULL) return false;

    /* 后端只接收通过验证的合法 TTAC 模块 */
    if (!ttac_module_validate_mode(module, TTAC_VALIDATE_GENERIC, &validation))
        return false;

    if (is_system) {
        if (map->initial_sp <= map->stack_guard ||
            map->initial_sp > map->dmem_bytes ||
            map->data_base >= map->initial_sp - map->stack_guard ||
            map->trap_vector < map->text_base + 24u ||
            map->trap_vector >= map->text_base + map->imem_bytes) {
            return false;
        }
        max_data_end = (uint64_t)map->initial_sp - map->stack_guard;
    } else {
        max_data_end = UINT64_C(0x100000000);
    }

    if (!build_module_layout(module, map->data_base, max_data_end,
                             structured_dump, &mod_layout))
        return false;

    if (structured_dump) {
        size_t i;
        if (fprintf(stream, "machine module %s (data_base=0x%08" PRIX32 ", data_bytes=%" PRIu32 ")\n",
                    module->name != NULL ? module->name : "minic",
                    mod_layout.data_base, mod_layout.total_data_bytes) < 0) {
            free(mod_layout.globals);
            return false;
        }
        for (i = 0; i < mod_layout.global_count; i++) {
            const GlobalSymbolLayout *gl = &mod_layout.globals[i];
            if (fprintf(stream, "  global @%s -> %s @ 0x%08" PRIX32 " (%" PRIu32 " bytes)\n",
                        gl->global->name, gl->asm_label, gl->address, gl->byte_size) < 0) {
                free(mod_layout.globals);
                return false;
            }
        }
    } else {
        if ((bopt & MINISYS_BOPT_RVC) != 0) {
            if (fputs("    .option rvc\n", stream) < 0) {
                free(mod_layout.globals);
                return false;
            }
        } else {
            if (fputs("    .option norvc\n", stream) < 0) {
                free(mod_layout.globals);
                return false;
            }
        }
        if (is_system) {
            if (!print_system_startup_and_trap(stream, module, &mod_layout, map)) {
                free(mod_layout.globals);
                return false;
            }
        } else {
            if (fprintf(stream, "    .text 0x%08" PRIX32 "\n", map->text_base) < 0) {
                free(mod_layout.globals);
                return false;
            }
        }
    }

    for (fn = module->functions; fn != NULL; fn = fn->next) {
        FunctionCodegenPlan plan;
        if (!fn->is_definition) continue;
        if (!plan_function_frame_and_regs(fn, bopt, &local_stats, &plan) ||
            !select_function_instructions(&mod_layout, &plan, bopt, &local_stats)) {
            destroy_function_plan(&plan);
            free(mod_layout.globals);
            return false;
        }
        if (structured_dump) {
            size_t b;
            const TtacBlock *blk = fn->blocks;
            if (fprintf(stream,
                        "function @%s: frame=%" PRId32 "B leaf=%s save_ra=%s saved_s_mask=0x%03" PRIX32 "\n",
                        fn->name, plan.frame_bytes,
                        plan.is_leaf ? "yes" : "no",
                        plan.save_ra ? "yes" : "no",
                        plan.saved_s_mask) < 0) {
                destroy_function_plan(&plan);
                free(mod_layout.globals);
                return false;
            }
            for (b = 0; b < plan.block_count && blk != NULL; b++, blk = blk->next) {
                size_t k;
                if (fprintf(stream, "  block %s (%zu insts):\n",
                            blk->label, plan.block_bufs[b].count) < 0) {
                    destroy_function_plan(&plan);
                    free(mod_layout.globals);
                    return false;
                }
                for (k = 0; k < plan.block_bufs[b].count; k++) {
                    if (!print_rv_inst(stream, &plan.block_bufs[b].insts[k])) {
                        destroy_function_plan(&plan);
                        free(mod_layout.globals);
                        return false;
                    }
                }
            }
        } else {
            if (!print_function_assembly(stream, &plan)) {
                destroy_function_plan(&plan);
                free(mod_layout.globals);
                return false;
            }
        }
        destroy_function_plan(&plan);
    }

    if (!structured_dump) {
        if (!print_data_section(stream, &mod_layout)) {
            free(mod_layout.globals);
            return false;
        }
    }

    free(mod_layout.globals);
    if (stats_out != NULL) *stats_out = local_stats;
    return true;
}

bool minisys_codegen_print_structured_ex(FILE *stream, const TtacModule *module,
                                         unsigned backend_opt_flags,
                                         MinisysCodegenStats *stats_out)
{
    MinisysMemoryMap map = minisys_memory_map_default();
    return emit_module_common(stream, module, &map, false, true,
                              backend_opt_flags, stats_out);
}

bool minisys_codegen_print_structured(FILE *stream, const TtacModule *module)
{
    return minisys_codegen_print_structured_ex(stream, module, MINISYS_BOPT_NONE, NULL);
}

bool minisys_codegen_print_assembly_ex(FILE *stream, const TtacModule *module,
                                       uint32_t data_base_address,
                                       unsigned backend_opt_flags,
                                       MinisysCodegenStats *stats_out)
{
    MinisysMemoryMap map = minisys_memory_map_default();
    map.data_base = data_base_address;
    return emit_module_common(stream, module, &map, false, false,
                              backend_opt_flags, stats_out);
}

bool minisys_codegen_print_assembly(FILE *stream, const TtacModule *module,
                                    uint32_t data_base_address)
{
    return minisys_codegen_print_assembly_ex(stream, module, data_base_address,
                                             MINISYS_BOPT_NONE, NULL);
}

bool minisys_codegen_print_system_assembly_ex(FILE *stream, const TtacModule *module,
                                              const MinisysMemoryMap *map,
                                              unsigned backend_opt_flags,
                                              MinisysCodegenStats *stats_out)
{
    MinisysMemoryMap def_map = minisys_memory_map_default();
    return emit_module_common(stream, module, map != NULL ? map : &def_map,
                              true, false, backend_opt_flags, stats_out);
}

bool minisys_codegen_print_system_assembly(FILE *stream, const TtacModule *module,
                                           const MinisysMemoryMap *map)
{
    return minisys_codegen_print_system_assembly_ex(stream, module, map,
                                                    MINISYS_BOPT_NONE, NULL);
}
