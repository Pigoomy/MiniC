/**
 * Minisys-RV 两遍 RISC-V 汇编器实现（RV32I + RV32M + Zicsr/M-Mode + 可选 RV32C 压缩）
 *
 * 采用「语法解析与伪指令展开 -> 单调不动点分支松弛与标签定址 -> 精确字节流编码」三阶段架构，
 * 100% 对齐硬件 rv_decoder.sv 与 rv_decompress.sv 位级译码表。
 */
#include "assembler.h"
#include "linker.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 错误报告与缓冲区辅助 ---------- */
static bool asm_error(MinisysAssembler *a, unsigned line, const char *fmt, ...)
{
    va_list args;
    if (a->error_message[0] != '\0') return false;
    a->error_line = line;
    va_start(args, fmt);
    (void)vsnprintf(a->error_message, sizeof(a->error_message), fmt, args);
    va_end(args);
    return false;
}

static char *dup_range(const char *start, size_t len)
{
    char *s = malloc(len + 1);
    if (s == NULL) return NULL;
    memcpy(s, start, len);
    s[len] = '\0';
    return s;
}

static bool buf_append_bytes(uint8_t **buf, size_t *size, size_t *cap,
                             const uint8_t *src, size_t len)
{
    if (len == 0) return true;
    if (*size + len > *cap) {
        size_t next = *cap == 0 ? 256 : *cap;
        uint8_t *grown;
        while (next < *size + len) {
            if (next > SIZE_MAX / 2) return false;
            next *= 2;
        }
        grown = realloc(*buf, next);
        if (grown == NULL) return false;
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *size, src, len);
    *size += len;
    return true;
}

static bool buf_append_u16_le(uint8_t **buf, size_t *size, size_t *cap, uint16_t v)
{
    uint8_t b[2];
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    return buf_append_bytes(buf, size, cap, b, 2);
}

static bool buf_append_u32_le(uint8_t **buf, size_t *size, size_t *cap, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
    return buf_append_bytes(buf, size, cap, b, 4);
}

/* ---------- 符号表 ---------- */
static MinisysAsmSymbol *find_symbol_mut(MinisysAssembler *a, const char *name)
{
    size_t i;
    for (i = 0; i < a->symbol_count; i++) {
        if (strcmp(a->symbols[i].name, name) == 0) return &a->symbols[i];
    }
    return NULL;
}

static const MinisysAsmSymbol *find_symbol(const MinisysAssembler *a, const char *name)
{
    size_t i;
    for (i = 0; i < a->symbol_count; i++) {
        if (strcmp(a->symbols[i].name, name) == 0) return &a->symbols[i];
    }
    return NULL;
}

static MinisysAsmSymbol *ensure_symbol(MinisysAssembler *a, const char *name)
{
    MinisysAsmSymbol *sym = find_symbol_mut(a, name);
    if (sym != NULL) return sym;
    if (a->symbol_count == a->symbol_capacity) {
        size_t next = a->symbol_capacity == 0 ? 32 : a->symbol_capacity * 2;
        MinisysAsmSymbol *grown = realloc(a->symbols, next * sizeof(*grown));
        if (grown == NULL) return NULL;
        a->symbols = grown;
        a->symbol_capacity = next;
    }
    sym = &a->symbols[a->symbol_count];
    memset(sym, 0, sizeof(*sym));
    sym->name = dup_range(name, strlen(name));
    if (sym->name == NULL) return NULL;
    a->symbol_count++;
    return sym;
}

/* ---------- 寄存器、CSR 与立即数表达式解析 ---------- */
static bool parse_register(const char *tok, int *reg_out)
{
    static const struct { const char *name; int num; } table[] = {
        {"zero", 0}, {"ra", 1},  {"sp", 2},  {"gp", 3},  {"tp", 4},
        {"t0", 5},   {"t1", 6},  {"t2", 7},  {"s0", 8},  {"fp", 8},
        {"s1", 9},   {"a0", 10}, {"a1", 11}, {"a2", 12}, {"a3", 13},
        {"a4", 14},  {"a5", 15}, {"a6", 16}, {"a7", 17}, {"s2", 18},
        {"s3", 19},  {"s4", 20}, {"s5", 21}, {"s6", 22}, {"s7", 23},
        {"s8", 24},  {"s9", 25}, {"s10",26}, {"s11",27}, {"t3", 28},
        {"t4", 29},  {"t5", 30}, {"t6", 31}
    };
    size_t i;
    if (tok == NULL || tok[0] == '\0') return false;
    if (tok[0] == 'x' || tok[0] == 'X') {
        char *end = NULL;
        unsigned long n;
        if (!isdigit((unsigned char)tok[1])) return false;
        n = strtoul(tok + 1, &end, 10);
        if (*end == '\0' && n <= 31ul) {
            *reg_out = (int)n;
            return true;
        }
        return false;
    }
    for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (strcmp(tok, table[i].name) == 0) {
            *reg_out = table[i].num;
            return true;
        }
    }
    return false;
}

static bool parse_int64_literal(const char *tok, int64_t *val_out)
{
    const char *p = tok;
    bool neg = false;
    unsigned long long mag;
    char *end = NULL;
    int base = 10;

    if (p == NULL || *p == '\0') return false;
    if (*p == '-') { neg = true; p++; }
    else if (*p == '+') { p++; }
    if (*p == '\0') return false;

    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
        if (*p == '\0') return false;
    } else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
        base = 2;
        p += 2;
        if (*p == '\0') return false;
    } else if (!isdigit((unsigned char)*p)) {
        return false;
    }

    errno = 0;
    mag = strtoull(p, &end, base);
    if (errno == ERANGE || end == NULL || *end != '\0' || mag > UINT64_C(0xFFFFFFFF))
        return false;
    if (neg) {
        if (mag > UINT64_C(2147483648)) return false;
        *val_out = -(int64_t)mag;
    } else {
        *val_out = (int64_t)mag;
    }
    return true;
}

static bool parse_csr(const char *tok, uint32_t *csr_out)
{
    static const struct { const char *name; uint32_t addr; } csrs[] = {
        {"mstatus",  0x300}, {"misa",     0x301}, {"mie",      0x304},
        {"mtvec",    0x305}, {"mscratch", 0x340}, {"mepc",     0x341},
        {"mcause",   0x342}, {"mtval",    0x343}, {"mip",      0x344},
        {"mcycle",   0xB00}, {"time",     0xC01}, {"minstret", 0xB02},
        {"mcycleh",  0xB80}, {"minstreth",0xB82}, {"mhartid",  0xF14}
    };
    size_t i;
    int64_t num = 0;
    for (i = 0; i < sizeof(csrs) / sizeof(csrs[0]); i++) {
        if (strcmp(tok, csrs[i].name) == 0) {
            *csr_out = csrs[i].addr;
            return true;
        }
    }
    if (parse_int64_literal(tok, &num) && num >= 0 && num <= 0xFFF) {
        *csr_out = (uint32_t)num;
        return true;
    }
    return false;
}

typedef enum RelocMod {
    RELOC_NONE = 0,
    RELOC_HI20,
    RELOC_LO12
} RelocMod;

typedef struct ExprSpec {
    bool has_symbol;
    RelocMod mod;
    char symbol[128];
    int64_t addend;
} ExprSpec;

static bool parse_expr_spec(const char *text, ExprSpec *out)
{
    const char *p = text;
    char inner[128];
    int64_t val = 0;

    memset(out, 0, sizeof(*out));
    if (p == NULL) return false;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '\0') return false;

    if (strncmp(p, "%hi(", 4) == 0 || strncmp(p, "%lo(", 4) == 0) {
        const char *rparen = strchr(p + 4, ')');
        size_t len;
        if (rparen == NULL || rparen[1] != '\0') return false;
        out->mod = (p[1] == 'h') ? RELOC_HI20 : RELOC_LO12;
        len = (size_t)(rparen - (p + 4));
        if (len == 0 || len >= sizeof(inner)) return false;
        memcpy(inner, p + 4, len);
        inner[len] = '\0';
        p = inner;
        while (isspace((unsigned char)*p)) p++;
    }

    if (parse_int64_literal(p, &val)) {
        out->has_symbol = false;
        out->addend = val;
        return true;
    }

    /* symbol [+|- offset] */
    {
        const char *s = p;
        size_t slen = 0;
        if (!(isalpha((unsigned char)*s) || *s == '_' || *s == '.')) return false;
        while (isalnum((unsigned char)s[slen]) || s[slen] == '_' || s[slen] == '.') slen++;
        if (slen == 0 || slen >= sizeof(out->symbol)) return false;
        memcpy(out->symbol, s, slen);
        out->symbol[slen] = '\0';
        out->has_symbol = true;
        s += slen;
        while (isspace((unsigned char)*s)) s++;
        if (*s == '\0') return true;
        if (*s == '+' || *s == '-') {
            char sign = *s++;
            char numbuf[64];
            size_t nlen = 0;
            while (isspace((unsigned char)*s)) s++;
            if (sign == '-') numbuf[nlen++] = '-';
            while (*s != '\0' && !isspace((unsigned char)*s) && nlen + 1 < sizeof(numbuf)) {
                numbuf[nlen++] = *s++;
            }
            numbuf[nlen] = '\0';
            while (isspace((unsigned char)*s)) s++;
            if (*s != '\0' || !parse_int64_literal(numbuf, &val)) return false;
            out->addend = val;
            return true;
        }
    }
    return false;
}

/* 解析 imm(rs1) 访存操作数（支持 12(sp)、%lo(sym)(t6)、(t0)） */
static bool parse_mem_operand(const char *text, ExprSpec *disp_out, int *base_reg_out)
{
    const char *lparen = strrchr(text, '(');
    const char *rparen;
    char reg_buf[32];
    char disp_buf[160];
    size_t rlen, dlen;

    if (lparen == NULL) return false;
    rparen = strchr(lparen + 1, ')');
    if (rparen == NULL || rparen[1] != '\0') return false;

    rlen = (size_t)(rparen - (lparen + 1));
    if (rlen == 0 || rlen >= sizeof(reg_buf)) return false;
    memcpy(reg_buf, lparen + 1, rlen);
    reg_buf[rlen] = '\0';
    if (!parse_register(reg_buf, base_reg_out)) return false;

    dlen = (size_t)(lparen - text);
    if (dlen >= sizeof(disp_buf)) return false;
    memcpy(disp_buf, text, dlen);
    disp_buf[dlen] = '\0';
    {
        char *p = disp_buf;
        while (isspace((unsigned char)*p)) p++;
        if (*p == '\0') {
            memset(disp_out, 0, sizeof(*disp_out));
            disp_out->addend = 0;
            return true;
        }
    }
    return parse_expr_spec(disp_buf, disp_out);
}

/* ---------- 内部条目表示 ---------- */
typedef enum AsmInsnKind {
    INSN_R = 0,     /* opcode, funct3, funct7, rd, rs1, rs2 */
    INSN_I,         /* opcode, funct3, rd, rs1, expr(simm12) */
    INSN_SHIFT_I,   /* opcode=0x13, funct3, funct7, rd, rs1, expr(shamt5) */
    INSN_S,         /* opcode=0x23, funct3, rs1(base), rs2(src), expr(simm12) */
    INSN_B,         /* opcode=0x63, funct3, rs1, rs2, expr(pc_rel); 可松弛为 6/8 字节远跳 */
    INSN_U,         /* opcode(0x37/0x17), rd, expr(uimm20) */
    INSN_J,         /* opcode=0x6F, rd, expr(pc_rel); 可松弛为 auipc+jalr 8 字节远调 */
    INSN_SYSTEM,    /* raw_word (ecall/ebreak/mret/wfi/fence/fence.i) */
    INSN_CSR_R,     /* funct3(1/2/3), rd, rs1, csr */
    INSN_CSR_I      /* funct3(5/6/7), rd, zimm5, csr */
} AsmInsnKind;

typedef enum AsmItemKind {
    ITEM_LABEL = 0,
    ITEM_ORG,
    ITEM_ALIGN,
    ITEM_SPACE,
    ITEM_DATA_VALUE, /* width = 1, 2, 4; expr */
    ITEM_BYTES,      /* raw string bytes */
    ITEM_INSN
} AsmItemKind;

typedef struct AsmItem {
    AsmItemKind kind;
    MinisysAsmSection section;
    unsigned line;
    bool rvc_enabled;
    bool force_32bit;    /* 单调松弛锁定：一旦扩展到 4B 或 8B，不再缩回 2B */
    bool force_far_jump; /* 分支/调用超出近跳范围时锁定远跳序列 */
    uint32_t offset;     /* Pass 1 计算出的段内字节偏移 */
    uint32_t byte_size;  /* Pass 1 计算出的该条目字节长度 */

    char label[128];
    uint32_t u32_arg;    /* org / align_bytes / space_bytes / data_width / raw_word / csr */
    uint8_t *raw_bytes;
    size_t raw_len;

    /* 指令字段 */
    AsmInsnKind ikind;
    uint8_t opcode;
    uint8_t funct3;
    uint8_t funct7;
    int rd;
    int rs1;
    int rs2;
    ExprSpec expr;
} AsmItem;

typedef struct AsmItemList {
    AsmItem *items;
    size_t count;
    size_t cap;
} AsmItemList;

static void item_list_destroy(AsmItemList *list)
{
    size_t i;
    for (i = 0; i < list->count; i++) free(list->items[i].raw_bytes);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static bool item_list_push(AsmItemList *list, const AsmItem *item)
{
    if (list->count == list->cap) {
        size_t next = list->cap == 0 ? 64 : list->cap * 2;
        AsmItem *grown = realloc(list->items, next * sizeof(*grown));
        if (grown == NULL) return false;
        list->items = grown;
        list->cap = next;
    }
    list->items[list->count++] = *item;
    return true;
}

/* ---------- RV32C 16 位可压缩性判定与位级编码（严格对齐 rv_decompress.sv） ---------- */
static bool is_creg(int r)
{
    return r >= 8 && r <= 15;
}

static uint16_t creg_bits(int r)
{
    return (uint16_t)((r - 8) & 7);
}

static bool resolve_expr_value(const MinisysAssembler *a, const ExprSpec *expr,
                               bool *known_out, int64_t *value_out)
{
    int64_t v = expr->addend;
    if (expr->has_symbol) {
        const MinisysAsmSymbol *sym = find_symbol(a, expr->symbol);
        if (sym == NULL || !sym->defined) {
            *known_out = false;
            return true;
        }
        v += (int64_t)sym->address;
    }
    if (expr->mod == RELOC_HI20) {
        uint32_t u = (uint32_t)((uint64_t)v & UINT64_C(0xFFFFFFFF));
        int32_t lo = (int32_t)(u & 0xFFFu);
        if (lo >= 0x800) lo -= 0x1000;
        v = (int64_t)(((u - (uint32_t)lo) >> 12) & 0xFFFFFu);
    } else if (expr->mod == RELOC_LO12) {
        uint32_t u = (uint32_t)((uint64_t)v & UINT64_C(0xFFFFFFFF));
        int32_t lo = (int32_t)(u & 0xFFFu);
        if (lo >= 0x800) lo -= 0x1000;
        v = (int64_t)lo;
    }
    *known_out = true;
    *value_out = v;
    return true;
}

/* 尝试编码为 16 位 RV32C 半字；成功返回 true 并写入 *ci_out */
static bool try_encode_rvc(const MinisysAssembler *a, const AsmItem *it,
                           uint32_t cur_pc, bool sym_known_only, uint16_t *ci_out)
{
    bool known = false;
    int64_t val = 0;

    if (!it->rvc_enabled || it->force_32bit || it->force_far_jump) return false;
    (void)resolve_expr_value(a, &it->expr, &known, &val);

    switch (it->ikind) {
    case INSN_R:
        if (it->opcode != 0x33 || it->funct7 == 0x01) return false; /* RV32M 无压缩形式 */
        /* c.mv: add rd, zero, rs2 (rd != 0, rs2 != 0) */
        if (it->funct7 == 0x00 && it->funct3 == 0 &&
            it->rd != 0 && it->rs1 == 0 && it->rs2 != 0) {
            *ci_out = (uint16_t)((4u << 13) | (0u << 12) |
                                 ((unsigned)it->rd << 7) | ((unsigned)it->rs2 << 2) | 2u);
            return true;
        }
        /* c.add: add rd, rd, rs2 或 add rd, rs2, rd (rd != 0, rs2 != 0) */
        if (it->funct7 == 0x00 && it->funct3 == 0 && it->rd != 0) {
            int other = (it->rs1 == it->rd) ? it->rs2 : ((it->rs2 == it->rd) ? it->rs1 : 0);
            if (other != 0) {
                *ci_out = (uint16_t)((4u << 13) | (1u << 12) |
                                     ((unsigned)it->rd << 7) | ((unsigned)other << 2) | 2u);
                return true;
            }
        }
        /* c.sub / c.xor / c.or / c.and (rd' == rs1', rs2') */
        if (is_creg(it->rd) && it->rs1 == it->rd && is_creg(it->rs2)) {
            int subop = -1;
            if (it->funct7 == 0x20 && it->funct3 == 0) subop = 0;      /* sub */
            else if (it->funct7 == 0x00 && it->funct3 == 4) subop = 1; /* xor */
            else if (it->funct7 == 0x00 && it->funct3 == 6) subop = 2; /* or  */
            else if (it->funct7 == 0x00 && it->funct3 == 7) subop = 3; /* and */
            if (subop >= 0) {
                *ci_out = (uint16_t)((4u << 13) | (3u << 10) |
                                     (creg_bits(it->rd) << 7) |
                                     ((unsigned)subop << 5) |
                                     (creg_bits(it->rs2) << 2) | 1u);
                return true;
            }
        }
        return false;

    case INSN_I:
        if (!known) return false;
        /* jalr: c.jr / c.jalr */
        if (it->opcode == 0x67 && it->funct3 == 0 && val == 0 && it->rs1 != 0) {
            if (it->rd == 0) {
                *ci_out = (uint16_t)((4u << 13) | (0u << 12) | ((unsigned)it->rs1 << 7) | 2u);
                return true;
            }
            if (it->rd == 1) {
                *ci_out = (uint16_t)((4u << 13) | (1u << 12) | ((unsigned)it->rs1 << 7) | 2u);
                return true;
            }
        }
        /* addi 系列 */
        if (it->opcode == 0x13 && it->funct3 == 0) {
            /* c.nop */
            if (it->rd == 0 && it->rs1 == 0 && val == 0) {
                *ci_out = 0x0001u;
                return true;
            }
            /* c.li: addi rd, zero, simm6 */
            if (it->rd != 0 && it->rs1 == 0 && val >= -32 && val <= 31) {
                uint32_t u = (uint32_t)val & 0x3Fu;
                *ci_out = (uint16_t)((2u << 13) | (((u >> 5) & 1u) << 12) |
                                     ((unsigned)it->rd << 7) | ((u & 0x1Fu) << 2) | 1u);
                return true;
            }
            /* c.mv: addi rd, rs1, 0 (rd != 0, rs1 != 0) */
            if (it->rd != 0 && it->rs1 != 0 && val == 0) {
                *ci_out = (uint16_t)((4u << 13) | (0u << 12) |
                                     ((unsigned)it->rd << 7) | ((unsigned)it->rs1 << 2) | 2u);
                return true;
            }
            /* c.addi16sp: addi sp, sp, nzimm10 */
            if (it->rd == 2 && it->rs1 == 2 && val != 0 &&
                (val & 15) == 0 && val >= -512 && val <= 496) {
                uint32_t u = (uint32_t)val & 0x3FFu;
                *ci_out = (uint16_t)((3u << 13) |
                                     (((u >> 9) & 1u) << 12) |
                                     (2u << 7) |
                                     (((u >> 4) & 1u) << 6) |
                                     (((u >> 6) & 1u) << 5) |
                                     (((u >> 7) & 3u) << 3) |
                                     (((u >> 5) & 1u) << 2) | 1u);
                return true;
            }
            /* c.addi4spn: addi rd', sp, nzuimm10 */
            if (is_creg(it->rd) && it->rs1 == 2 && val > 0 &&
                (val & 3) == 0 && val <= 1020) {
                uint32_t u = (uint32_t)val;
                *ci_out = (uint16_t)((0u << 13) |
                                     (((u >> 4) & 3u) << 11) |
                                     (((u >> 6) & 0xFu) << 7) |
                                     (((u >> 2) & 1u) << 6) |
                                     (((u >> 3) & 1u) << 5) |
                                     (creg_bits(it->rd) << 2) | 0u);
                return true;
            }
            /* c.addi: addi rd, rd, simm6 */
            if (it->rd != 0 && it->rs1 == it->rd && val >= -32 && val <= 31) {
                uint32_t u = (uint32_t)val & 0x3Fu;
                *ci_out = (uint16_t)((0u << 13) | (((u >> 5) & 1u) << 12) |
                                     ((unsigned)it->rd << 7) | ((u & 0x1Fu) << 2) | 1u);
                return true;
            }
        }
        /* c.andi: andi rd', rd', simm6 */
        if (it->opcode == 0x13 && it->funct3 == 7 &&
            is_creg(it->rd) && it->rs1 == it->rd && val >= -32 && val <= 31) {
            uint32_t u = (uint32_t)val & 0x3Fu;
            *ci_out = (uint16_t)((4u << 13) | (((u >> 5) & 1u) << 12) |
                                 (2u << 10) | (creg_bits(it->rd) << 7) |
                                 ((u & 0x1Fu) << 2) | 1u);
            return true;
        }
        /* lw: c.lwsp / c.lw */
        if (it->opcode == 0x03 && it->funct3 == 2 && val >= 0 && (val & 3) == 0) {
            if (it->rd != 0 && it->rs1 == 2 && val <= 252) {
                uint32_t u = (uint32_t)val;
                *ci_out = (uint16_t)((2u << 13) |
                                     (((u >> 5) & 1u) << 12) |
                                     ((unsigned)it->rd << 7) |
                                     (((u >> 2) & 7u) << 4) |
                                     (((u >> 6) & 3u) << 2) | 2u);
                return true;
            }
            if (is_creg(it->rd) && is_creg(it->rs1) && val <= 124) {
                uint32_t u = (uint32_t)val;
                *ci_out = (uint16_t)((2u << 13) |
                                     (((u >> 3) & 7u) << 10) |
                                     (creg_bits(it->rs1) << 7) |
                                     (((u >> 2) & 1u) << 6) |
                                     (((u >> 6) & 1u) << 5) |
                                     (creg_bits(it->rd) << 2) | 0u);
                return true;
            }
        }
        return false;

    case INSN_SHIFT_I:
        if (!known || val < 0 || val > 31) return false;
        /* c.slli */
        if (it->funct3 == 1 && it->funct7 == 0 && it->rd != 0 && it->rs1 == it->rd) {
            *ci_out = (uint16_t)((0u << 13) | ((unsigned)it->rd << 7) |
                                 (((uint32_t)val & 0x1Fu) << 2) | 2u);
            return true;
        }
        /* c.srli / c.srai */
        if (it->funct3 == 5 && is_creg(it->rd) && it->rs1 == it->rd &&
            (it->funct7 == 0x00 || it->funct7 == 0x20)) {
            uint32_t sub = (it->funct7 == 0x20) ? 1u : 0u;
            *ci_out = (uint16_t)((4u << 13) | (sub << 10) |
                                 (creg_bits(it->rd) << 7) |
                                 (((uint32_t)val & 0x1Fu) << 2) | 1u);
            return true;
        }
        return false;

    case INSN_S:
        if (!known || it->funct3 != 2 || val < 0 || (val & 3) != 0) return false;
        /* c.swsp */
        if (it->rs1 == 2 && val <= 252) {
            uint32_t u = (uint32_t)val;
            *ci_out = (uint16_t)((6u << 13) |
                                 (((u >> 2) & 0xFu) << 9) |
                                 (((u >> 6) & 3u) << 7) |
                                 ((unsigned)it->rs2 << 2) | 2u);
            return true;
        }
        /* c.sw */
        if (is_creg(it->rs1) && is_creg(it->rs2) && val <= 124) {
            uint32_t u = (uint32_t)val;
            *ci_out = (uint16_t)((6u << 13) |
                                 (((u >> 3) & 7u) << 10) |
                                 (creg_bits(it->rs1) << 7) |
                                 (((u >> 2) & 1u) << 6) |
                                 (((u >> 6) & 1u) << 5) |
                                 (creg_bits(it->rs2) << 2) | 0u);
            return true;
        }
        return false;

    case INSN_U:
        if (!known || it->opcode != 0x37 || it->rd == 0 || it->rd == 2) return false;
        {
            uint32_t u20 = (uint32_t)val & 0xFFFFFu;
            int32_t s20 = (u20 & 0x80000u) != 0
                ? (int32_t)(u20 | 0xFFF00000u) : (int32_t)u20;
            if (s20 != 0 && s20 >= -32 && s20 <= 31) {
                uint32_t u = (uint32_t)s20 & 0x3Fu;
                *ci_out = (uint16_t)((3u << 13) | (((u >> 5) & 1u) << 12) |
                                     ((unsigned)it->rd << 7) | ((u & 0x1Fu) << 2) | 1u);
                return true;
            }
        }
        return false;

    case INSN_B:
        if ((it->funct3 == 0 || it->funct3 == 1) && is_creg(it->rs1) && it->rs2 == 0) {
            int64_t rel;
            if (!known) {
                if (sym_known_only) return false;
                *ci_out = 0;
                return true; /* 首轮乐观假定 2 字节，若松弛超界则单调升级为 4 字节 */
            }
            rel = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
            if ((rel & 1) == 0 && rel >= -256 && rel <= 254) {
                uint32_t u = (uint32_t)rel & 0x1FFu;
                uint32_t op3 = (it->funct3 == 1) ? 7u : 6u;
                *ci_out = (uint16_t)((op3 << 13) |
                                     (((u >> 8) & 1u) << 12) |
                                     (((u >> 3) & 3u) << 10) |
                                     (creg_bits(it->rs1) << 7) |
                                     (((u >> 6) & 3u) << 5) |
                                     (((u >> 1) & 3u) << 3) |
                                     (((u >> 5) & 1u) << 2) | 1u);
                return true;
            }
        }
        return false;

    case INSN_J:
        if (it->rd == 0 || it->rd == 1) {
            int64_t rel;
            if (!known) {
                if (sym_known_only) return false;
                *ci_out = 0;
                return true;
            }
            rel = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
            if ((rel & 1) == 0 && rel >= -2048 && rel <= 2046) {
                uint32_t u = (uint32_t)rel & 0xFFFu;
                uint32_t op3 = (it->rd == 1) ? 1u : 5u;
                *ci_out = (uint16_t)((op3 << 13) |
                                     (((u >> 11) & 1u) << 12) |
                                     (((u >> 4) & 1u) << 11) |
                                     (((u >> 8) & 3u) << 9) |
                                     (((u >> 10) & 1u) << 8) |
                                     (((u >> 6) & 1u) << 7) |
                                     (((u >> 7) & 1u) << 6) |
                                     (((u >> 1) & 7u) << 3) |
                                     (((u >> 5) & 1u) << 2) | 1u);
                return true;
            }
        }
        return false;

    case INSN_SYSTEM:
        if (it->u32_arg == 0x00100073u) { /* c.ebreak */
            *ci_out = 0x9002u;
            return true;
        }
        return false;

    default:
        return false;
    }
}

/* ---------- 32 位标准指令编码 ---------- */
static uint32_t enc_r(uint8_t f7, int rs2, int rs1, uint8_t f3, int rd, uint8_t op)
{
    return (((uint32_t)f7 & 0x7Fu) << 25) | (((uint32_t)rs2 & 0x1Fu) << 20) |
           (((uint32_t)rs1 & 0x1Fu) << 15) | (((uint32_t)f3 & 0x7u) << 12) |
           (((uint32_t)rd & 0x1Fu) << 7) | ((uint32_t)op & 0x7Fu);
}

static uint32_t enc_i(int32_t imm, int rs1, uint8_t f3, int rd, uint8_t op)
{
    uint32_t u = (uint32_t)imm & 0xFFFu;
    return (u << 20) | (((uint32_t)rs1 & 0x1Fu) << 15) |
           (((uint32_t)f3 & 0x7u) << 12) | (((uint32_t)rd & 0x1Fu) << 7) |
           ((uint32_t)op & 0x7Fu);
}

static uint32_t enc_s(int32_t imm, int rs2, int rs1, uint8_t f3, uint8_t op)
{
    uint32_t u = (uint32_t)imm & 0xFFFu;
    return ((u >> 5) << 25) | (((uint32_t)rs2 & 0x1Fu) << 20) |
           (((uint32_t)rs1 & 0x1Fu) << 15) | (((uint32_t)f3 & 0x7u) << 12) |
           ((u & 0x1Fu) << 7) | ((uint32_t)op & 0x7Fu);
}

static uint32_t enc_b(int32_t off, int rs2, int rs1, uint8_t f3, uint8_t op)
{
    uint32_t u = (uint32_t)off & 0x1FFFu;
    uint32_t b12 = (u >> 12) & 1u;
    uint32_t b11 = (u >> 11) & 1u;
    uint32_t b10_5 = (u >> 5) & 0x3Fu;
    uint32_t b4_1 = (u >> 1) & 0xFu;
    return (b12 << 31) | (b10_5 << 25) | (((uint32_t)rs2 & 0x1Fu) << 20) |
           (((uint32_t)rs1 & 0x1Fu) << 15) | (((uint32_t)f3 & 0x7u) << 12) |
           (b4_1 << 8) | (b11 << 7) | ((uint32_t)op & 0x7Fu);
}

static uint32_t enc_u(uint32_t imm20, int rd, uint8_t op)
{
    return ((imm20 & 0xFFFFFu) << 12) | (((uint32_t)rd & 0x1Fu) << 7) | ((uint32_t)op & 0x7Fu);
}

static uint32_t enc_j(int32_t off, int rd, uint8_t op)
{
    uint32_t u = (uint32_t)off & 0x1FFFFFu;
    uint32_t b20 = (u >> 20) & 1u;
    uint32_t b19_12 = (u >> 12) & 0xFFu;
    uint32_t b11 = (u >> 11) & 1u;
    uint32_t b10_1 = (u >> 1) & 0x3FFu;
    return (b20 << 31) | (b10_1 << 21) | (b11 << 20) |
           (b19_12 << 12) | (((uint32_t)rd & 0x1Fu) << 7) | ((uint32_t)op & 0x7Fu);
}

/* ---------- 单行切分与指令解析 ---------- */
static void trim_inplace(char *s)
{
    size_t len;
    char *p = s;
    while (isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
}

static size_t split_comma_args(char *rest, char **args, size_t max_args)
{
    size_t count = 0;
    char *p = rest;
    int paren_depth = 0;
    bool in_str = false;
    char *start = p;

    trim_inplace(p);
    if (*p == '\0') return 0;

    for (; *p != '\0'; p++) {
        if (*p == '"' && (p == rest || p[-1] != '\\')) in_str = !in_str;
        else if (!in_str) {
            if (*p == '(') paren_depth++;
            else if (*p == ')' && paren_depth > 0) paren_depth--;
            else if (*p == ',' && paren_depth == 0) {
                if (count >= max_args) return max_args + 1;
                *p = '\0';
                trim_inplace(start);
                args[count++] = start;
                start = p + 1;
            }
        }
    }
    if (count >= max_args) return max_args + 1;
    trim_inplace(start);
    args[count++] = start;
    return count;
}

static bool push_insn(AsmItemList *list, MinisysAsmSection sec, unsigned line, bool rvc,
                      AsmInsnKind ikind, uint8_t opcode, uint8_t f3, uint8_t f7,
                      int rd, int rs1, int rs2, ExprSpec expr, uint32_t u32_arg)
{
    AsmItem it;
    memset(&it, 0, sizeof(it));
    it.kind = ITEM_INSN;
    it.section = sec;
    it.line = line;
    it.rvc_enabled = rvc;
    it.ikind = ikind;
    it.opcode = opcode;
    it.funct3 = f3;
    it.funct7 = f7;
    it.rd = rd;
    it.rs1 = rs1;
    it.rs2 = rs2;
    it.expr = expr;
    it.u32_arg = u32_arg;
    return item_list_push(list, &it);
}

static ExprSpec const_expr(int64_t val)
{
    ExprSpec e;
    memset(&e, 0, sizeof(e));
    e.addend = val;
    return e;
}

static bool parse_instruction(MinisysAssembler *a, AsmItemList *list,
                              MinisysAsmSection sec, unsigned line, bool rvc,
                              const char *mnem, char **args, size_t argc)
{
    static const struct { const char *name; uint8_t f3; uint8_t f7; } r_ops[] = {
        {"add", 0, 0x00}, {"sub", 0, 0x20}, {"sll", 1, 0x00}, {"slt", 2, 0x00},
        {"sltu",3, 0x00}, {"xor", 4, 0x00}, {"srl", 5, 0x00}, {"sra", 5, 0x20},
        {"or",  6, 0x00}, {"and", 7, 0x00},
        {"mul",    0, 0x01}, {"mulh",   1, 0x01}, {"mulhsu", 2, 0x01}, {"mulhu", 3, 0x01},
        {"div",    4, 0x01}, {"divu",   5, 0x01}, {"rem",    6, 0x01}, {"remu",  7, 0x01}
    };
    static const struct { const char *name; uint8_t f3; } i_alu_ops[] = {
        {"addi", 0}, {"slti", 2}, {"sltiu", 3}, {"xori", 4}, {"ori", 6}, {"andi", 7}
    };
    static const struct { const char *name; uint8_t f3; } loads[] = {
        {"lb", 0}, {"lh", 1}, {"lw", 2}, {"lbu", 4}, {"lhu", 5}
    };
    static const struct { const char *name; uint8_t f3; } stores[] = {
        {"sb", 0}, {"sh", 1}, {"sw", 2}
    };
    static const struct { const char *name; uint8_t f3; bool swap; } branches[] = {
        {"beq",  0, false}, {"bne",  1, false}, {"blt",  4, false},
        {"bge",  5, false}, {"bltu", 6, false}, {"bgeu", 7, false},
        {"bgt",  4, true},  {"ble",  5, true},  {"bgtu", 6, true},  {"bleu", 7, true}
    };
    static const struct { const char *name; uint8_t f3; bool zero_lhs; } zbranches[] = {
        {"beqz", 0, false}, {"bnez", 1, false}, {"bltz", 4, false},
        {"bgez", 5, false}, {"blez", 5, true},  {"bgtz", 4, true}
    };
    size_t i;
    int rd, rs1, rs2;
    ExprSpec expr;

    if (sec != MINISYS_SEC_TEXT) {
        return asm_error(a, line, "instructions are only valid in .text section");
    }

    /* 无参系统/伪指令 */
    if (strcmp(mnem, "nop") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_I, 0x13, 0, 0, 0, 0, 0, const_expr(0), 0);
    if (strcmp(mnem, "ret") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_I, 0x67, 0, 0, 0, 1, 0, const_expr(0), 0);
    if (strcmp(mnem, "ecall") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_SYSTEM, 0x73, 0, 0, 0, 0, 0, const_expr(0), 0x00000073u);
    if (strcmp(mnem, "ebreak") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_SYSTEM, 0x73, 0, 0, 0, 0, 0, const_expr(0), 0x00100073u);
    if (strcmp(mnem, "mret") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_SYSTEM, 0x73, 0, 0, 0, 0, 0, const_expr(0), 0x30200073u);
    if (strcmp(mnem, "wfi") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_SYSTEM, 0x73, 0, 0, 0, 0, 0, const_expr(0), 0x10500073u);
    if (strcmp(mnem, "fence") == 0 && argc <= 2)
        return push_insn(list, sec, line, rvc, INSN_SYSTEM, 0x0F, 0, 0, 0, 0, 0, const_expr(0), 0x0FF0000Fu);
    if (strcmp(mnem, "fence.i") == 0 && argc == 0)
        return push_insn(list, sec, line, rvc, INSN_SYSTEM, 0x0F, 1, 0, 0, 0, 0, const_expr(0), 0x0000100Fu);

    /* li rd, imm32 */
    if (strcmp(mnem, "li") == 0) {
        int64_t val = 0;
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_int64_literal(args[1], &val))
            return asm_error(a, line, "invalid operands for li");
        {
            uint32_t u = (uint32_t)((uint64_t)val & UINT64_C(0xFFFFFFFF));
            int32_t s = (int32_t)u;
            if (s >= -2048 && s <= 2047) {
                return push_insn(list, sec, line, rvc, INSN_I, 0x13, 0, 0, rd, 0, 0, const_expr(s), 0);
            } else {
                int32_t lo = (int32_t)(u & 0xFFFu);
                uint32_t hi;
                if (lo >= 0x800) lo -= 0x1000;
                hi = ((u - (uint32_t)lo) >> 12) & 0xFFFFFu;
                if (!push_insn(list, sec, line, rvc, INSN_U, 0x37, 0, 0, rd, 0, 0, const_expr(hi), 0))
                    return false;
                if (lo != 0 &&
                    !push_insn(list, sec, line, rvc, INSN_I, 0x13, 0, 0, rd, rd, 0, const_expr(lo), 0))
                    return false;
                return true;
            }
        }
    }

    /* la rd, symbol */
    if (strcmp(mnem, "la") == 0) {
        ExprSpec hi_e, lo_e;
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_expr_spec(args[1], &expr) ||
            expr.mod != RELOC_NONE)
            return asm_error(a, line, "invalid operands for la");
        hi_e = expr; hi_e.mod = RELOC_HI20;
        lo_e = expr; lo_e.mod = RELOC_LO12;
        return push_insn(list, sec, line, rvc, INSN_U, 0x37, 0, 0, rd, 0, 0, hi_e, 0) &&
               push_insn(list, sec, line, rvc, INSN_I, 0x13, 0, 0, rd, rd, 0, lo_e, 0);
    }

    /* 二操作数常用伪指令：mv, not, neg, seqz, snez, sltz, sgtz */
    if (strcmp(mnem, "mv") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for mv");
        return push_insn(list, sec, line, rvc, INSN_I, 0x13, 0, 0, rd, rs1, 0, const_expr(0), 0);
    }
    if (strcmp(mnem, "not") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for not");
        return push_insn(list, sec, line, rvc, INSN_I, 0x13, 4, 0, rd, rs1, 0, const_expr(-1), 0);
    }
    if (strcmp(mnem, "neg") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for neg");
        return push_insn(list, sec, line, rvc, INSN_R, 0x33, 0, 0x20, rd, 0, rs1, const_expr(0), 0);
    }
    if (strcmp(mnem, "seqz") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for seqz");
        return push_insn(list, sec, line, rvc, INSN_I, 0x13, 3, 0, rd, rs1, 0, const_expr(1), 0);
    }
    if (strcmp(mnem, "snez") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for snez");
        return push_insn(list, sec, line, rvc, INSN_R, 0x33, 3, 0, rd, 0, rs1, const_expr(0), 0);
    }
    if (strcmp(mnem, "sltz") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for sltz");
        return push_insn(list, sec, line, rvc, INSN_R, 0x33, 2, 0, rd, rs1, 0, const_expr(0), 0);
    }
    if (strcmp(mnem, "sgtz") == 0) {
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for sgtz");
        return push_insn(list, sec, line, rvc, INSN_R, 0x33, 2, 0, rd, 0, rs1, const_expr(0), 0);
    }

    /* R-type (RV32I + RV32M) */
    for (i = 0; i < sizeof(r_ops) / sizeof(r_ops[0]); i++) {
        if (strcmp(mnem, r_ops[i].name) == 0) {
            if (argc != 3 || !parse_register(args[0], &rd) ||
                !parse_register(args[1], &rs1) || !parse_register(args[2], &rs2))
                return asm_error(a, line, "invalid operands for %s", mnem);
            return push_insn(list, sec, line, rvc, INSN_R, 0x33,
                             r_ops[i].f3, r_ops[i].f7, rd, rs1, rs2, const_expr(0), 0);
        }
    }

    /* I-type ALU */
    for (i = 0; i < sizeof(i_alu_ops) / sizeof(i_alu_ops[0]); i++) {
        if (strcmp(mnem, i_alu_ops[i].name) == 0) {
            if (argc != 3 || !parse_register(args[0], &rd) ||
                !parse_register(args[1], &rs1) || !parse_expr_spec(args[2], &expr))
                return asm_error(a, line, "invalid operands for %s", mnem);
            return push_insn(list, sec, line, rvc, INSN_I, 0x13,
                             i_alu_ops[i].f3, 0, rd, rs1, 0, expr, 0);
        }
    }

    /* Shift-Immediate */
    if (strcmp(mnem, "slli") == 0 || strcmp(mnem, "srli") == 0 || strcmp(mnem, "srai") == 0) {
        uint8_t f3 = (mnem[1] == 'l') ? 1 : 5;
        uint8_t f7 = (mnem[2] == 'a') ? 0x20 : 0x00;
        if (argc != 3 || !parse_register(args[0], &rd) ||
            !parse_register(args[1], &rs1) || !parse_expr_spec(args[2], &expr))
            return asm_error(a, line, "invalid operands for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_SHIFT_I, 0x13, f3, f7, rd, rs1, 0, expr, 0);
    }

    /* Loads */
    for (i = 0; i < sizeof(loads) / sizeof(loads[0]); i++) {
        if (strcmp(mnem, loads[i].name) == 0) {
            if (argc != 2 || !parse_register(args[0], &rd) ||
                !parse_mem_operand(args[1], &expr, &rs1))
                return asm_error(a, line, "invalid operands for %s", mnem);
            return push_insn(list, sec, line, rvc, INSN_I, 0x03,
                             loads[i].f3, 0, rd, rs1, 0, expr, 0);
        }
    }

    /* Stores */
    for (i = 0; i < sizeof(stores) / sizeof(stores[0]); i++) {
        if (strcmp(mnem, stores[i].name) == 0) {
            if (argc != 2 || !parse_register(args[0], &rs2) ||
                !parse_mem_operand(args[1], &expr, &rs1))
                return asm_error(a, line, "invalid operands for %s", mnem);
            return push_insn(list, sec, line, rvc, INSN_S, 0x23,
                             stores[i].f3, 0, 0, rs1, rs2, expr, 0);
        }
    }

    /* lui / auipc */
    if (strcmp(mnem, "lui") == 0 || strcmp(mnem, "auipc") == 0) {
        uint8_t op = (mnem[0] == 'l') ? 0x37 : 0x17;
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_expr_spec(args[1], &expr))
            return asm_error(a, line, "invalid operands for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_U, op, 0, 0, rd, 0, 0, expr, 0);
    }

    /* Conditional Branches (3-operand & 2-operand zero branches) */
    for (i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
        if (strcmp(mnem, branches[i].name) == 0) {
            if (argc != 3 || !parse_register(args[0], &rs1) ||
                !parse_register(args[1], &rs2) || !parse_expr_spec(args[2], &expr))
                return asm_error(a, line, "invalid operands for %s", mnem);
            if (branches[i].swap) { int tmp = rs1; rs1 = rs2; rs2 = tmp; }
            return push_insn(list, sec, line, rvc, INSN_B, 0x63,
                             branches[i].f3, 0, 0, rs1, rs2, expr, 0);
        }
    }
    for (i = 0; i < sizeof(zbranches) / sizeof(zbranches[0]); i++) {
        if (strcmp(mnem, zbranches[i].name) == 0) {
            if (argc != 2 || !parse_register(args[0], &rs1) || !parse_expr_spec(args[1], &expr))
                return asm_error(a, line, "invalid operands for %s", mnem);
            if (zbranches[i].zero_lhs) {
                return push_insn(list, sec, line, rvc, INSN_B, 0x63,
                                 zbranches[i].f3, 0, 0, 0, rs1, expr, 0);
            }
            return push_insn(list, sec, line, rvc, INSN_B, 0x63,
                             zbranches[i].f3, 0, 0, rs1, 0, expr, 0);
        }
    }

    /* Jumps & Calls: j, jal, call, tail, jr, jalr */
    if (strcmp(mnem, "j") == 0) {
        if (argc != 1 || !parse_expr_spec(args[0], &expr))
            return asm_error(a, line, "invalid target for j");
        return push_insn(list, sec, line, rvc, INSN_J, 0x6F, 0, 0, 0, 0, 0, expr, 0);
    }
    if (strcmp(mnem, "call") == 0 || strcmp(mnem, "tail") == 0) {
        int link_rd = (mnem[0] == 'c') ? 1 : 0;
        if (argc != 1 || !parse_expr_spec(args[0], &expr))
            return asm_error(a, line, "invalid target for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_J, 0x6F, 0, 0, link_rd, 0, 0, expr, 0);
    }
    if (strcmp(mnem, "jal") == 0) {
        if (argc == 1) {
            if (!parse_expr_spec(args[0], &expr)) return asm_error(a, line, "invalid jal target");
            return push_insn(list, sec, line, rvc, INSN_J, 0x6F, 0, 0, 1, 0, 0, expr, 0);
        }
        if (argc == 2 && parse_register(args[0], &rd) && parse_expr_spec(args[1], &expr)) {
            return push_insn(list, sec, line, rvc, INSN_J, 0x6F, 0, 0, rd, 0, 0, expr, 0);
        }
        return asm_error(a, line, "invalid operands for jal");
    }
    if (strcmp(mnem, "jr") == 0) {
        if (argc != 1 || !parse_register(args[0], &rs1))
            return asm_error(a, line, "invalid operand for jr");
        return push_insn(list, sec, line, rvc, INSN_I, 0x67, 0, 0, 0, rs1, 0, const_expr(0), 0);
    }
    if (strcmp(mnem, "jalr") == 0) {
        if (argc == 1 && parse_register(args[0], &rs1)) {
            return push_insn(list, sec, line, rvc, INSN_I, 0x67, 0, 0, 1, rs1, 0, const_expr(0), 0);
        }
        if (argc == 2 && parse_register(args[0], &rd) && parse_mem_operand(args[1], &expr, &rs1)) {
            return push_insn(list, sec, line, rvc, INSN_I, 0x67, 0, 0, rd, rs1, 0, expr, 0);
        }
        if (argc == 3 && parse_register(args[0], &rd) &&
            parse_register(args[1], &rs1) && parse_expr_spec(args[2], &expr)) {
            return push_insn(list, sec, line, rvc, INSN_I, 0x67, 0, 0, rd, rs1, 0, expr, 0);
        }
        return asm_error(a, line, "invalid operands for jalr");
    }

    /* Zicsr instructions & CSR pseudos */
    if (strcmp(mnem, "csrrw") == 0 || strcmp(mnem, "csrrs") == 0 || strcmp(mnem, "csrrc") == 0) {
        uint8_t f3 = mnem[4] == 'w' ? 1 : (mnem[4] == 's' ? 2 : 3);
        uint32_t csr = 0;
        if (argc != 3 || !parse_register(args[0], &rd) ||
            !parse_csr(args[1], &csr) || !parse_register(args[2], &rs1))
            return asm_error(a, line, "invalid operands for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_CSR_R, 0x73, f3, 0, rd, rs1, 0, const_expr(0), csr);
    }
    if (strcmp(mnem, "csrrwi") == 0 || strcmp(mnem, "csrrsi") == 0 || strcmp(mnem, "csrrci") == 0) {
        uint8_t f3 = mnem[4] == 'w' ? 5 : (mnem[4] == 's' ? 6 : 7);
        uint32_t csr = 0;
        int64_t zimm = 0;
        if (argc != 3 || !parse_register(args[0], &rd) ||
            !parse_csr(args[1], &csr) || !parse_int64_literal(args[2], &zimm) ||
            zimm < 0 || zimm > 31)
            return asm_error(a, line, "invalid operands for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_CSR_I, 0x73, f3, 0, rd, (int)zimm, 0, const_expr(0), csr);
    }
    if (strcmp(mnem, "csrr") == 0) {
        uint32_t csr = 0;
        if (argc != 2 || !parse_register(args[0], &rd) || !parse_csr(args[1], &csr))
            return asm_error(a, line, "invalid operands for csrr");
        return push_insn(list, sec, line, rvc, INSN_CSR_R, 0x73, 2, 0, rd, 0, 0, const_expr(0), csr);
    }
    if (strcmp(mnem, "csrw") == 0 || strcmp(mnem, "csrs") == 0 || strcmp(mnem, "csrc") == 0) {
        uint8_t f3 = mnem[3] == 'w' ? 1 : (mnem[3] == 's' ? 2 : 3);
        uint32_t csr = 0;
        if (argc != 2 || !parse_csr(args[0], &csr) || !parse_register(args[1], &rs1))
            return asm_error(a, line, "invalid operands for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_CSR_R, 0x73, f3, 0, 0, rs1, 0, const_expr(0), csr);
    }
    if (strcmp(mnem, "csrwi") == 0 || strcmp(mnem, "csrsi") == 0 || strcmp(mnem, "csrci") == 0) {
        uint8_t f3 = mnem[3] == 'w' ? 5 : (mnem[3] == 's' ? 6 : 7);
        uint32_t csr = 0;
        int64_t zimm = 0;
        if (argc != 2 || !parse_csr(args[0], &csr) ||
            !parse_int64_literal(args[1], &zimm) || zimm < 0 || zimm > 31)
            return asm_error(a, line, "invalid operands for %s", mnem);
        return push_insn(list, sec, line, rvc, INSN_CSR_I, 0x73, f3, 0, 0, (int)zimm, 0, const_expr(0), csr);
    }

    return asm_error(a, line, "unknown instruction mnemonic '%s'", mnem);
}

static bool parse_string_literal(const char *arg, uint8_t **bytes_out,
                                 size_t *len_out, bool null_terminate)
{
    size_t slen = strlen(arg);
    uint8_t *buf;
    size_t out_idx = 0;
    size_t i;

    if (slen < 2 || arg[0] != '"' || arg[slen - 1] != '"') return false;
    buf = malloc(slen + 1);
    if (buf == NULL) return false;

    for (i = 1; i + 1 < slen; i++) {
        unsigned char ch = (unsigned char)arg[i];
        if (ch == '\\') {
            if (i + 2 >= slen) { free(buf); return false; }
            i++;
            switch (arg[i]) {
            case 'n': ch = '\n'; break;
            case 'r': ch = '\r'; break;
            case 't': ch = '\t'; break;
            case '0': ch = '\0'; break;
            case '\\': ch = '\\'; break;
            case '"': ch = '"'; break;
            default: ch = (unsigned char)arg[i]; break;
            }
        }
        buf[out_idx++] = ch;
    }
    if (null_terminate) buf[out_idx++] = 0;
    *bytes_out = buf;
    *len_out = out_idx;
    return true;
}

static bool parse_assembly_lines(MinisysAssembler *a, const char *source, AsmItemList *list)
{
    MinisysAsmSection cur_sec = MINISYS_SEC_TEXT;
    bool cur_rvc = a->enable_rvc;
    const char *cursor = source;
    unsigned line_no = 1;

    while (*cursor != '\0') {
        const char *eol = strchr(cursor, '\n');
        size_t raw_len = eol != NULL ? (size_t)(eol - cursor) : strlen(cursor);
        char *line_buf = dup_range(cursor, raw_len);
        char *p;
        bool in_str = false;

        if (line_buf == NULL) return asm_error(a, line_no, "out of memory");

        /* 剥离注释（#、;、//，忽略双引号内字符） */
        for (p = line_buf; *p != '\0'; p++) {
            if (*p == '"' && (p == line_buf || p[-1] != '\\')) in_str = !in_str;
            else if (!in_str) {
                if (*p == '#' || *p == ';' || (p[0] == '/' && p[1] == '/')) {
                    *p = '\0';
                    break;
                }
            }
        }
        trim_inplace(line_buf);

        /* 循环提取行首一个或多个 label: */
        p = line_buf;
        while (*p != '\0') {
            char *colon = NULL;
            char *scan = p;
            in_str = false;
            while (*scan != '\0' && !isspace((unsigned char)*scan)) {
                if (*scan == '"') in_str = !in_str;
                if (!in_str && *scan == ':') { colon = scan; break; }
                scan++;
            }
            if (colon == NULL) break;
            *colon = '\0';
            if (*p == '\0' || strlen(p) >= 128) {
                free(line_buf);
                return asm_error(a, line_no, "invalid label definition");
            }
            {
                MinisysAsmSymbol *sym = ensure_symbol(a, p);
                AsmItem lit;
                if (sym == NULL) { free(line_buf); return asm_error(a, line_no, "out of memory"); }
                if (sym->defined) {
                    (void)asm_error(a, line_no, "duplicate label '%s'", p);
                    free(line_buf);
                    return false;
                }
                sym->defined = true;
                sym->section = cur_sec;

                memset(&lit, 0, sizeof(lit));
                lit.kind = ITEM_LABEL;
                lit.section = cur_sec;
                lit.line = line_no;
                strncpy(lit.label, p, sizeof(lit.label) - 1);
                if (!item_list_push(list, &lit)) {
                    free(line_buf);
                    return asm_error(a, line_no, "out of memory");
                }
            }
            p = colon + 1;
            while (isspace((unsigned char)*p)) p++;
        }

        if (*p != '\0') {
            char *tok_end = p;
            char *rest;
            char *args[64];
            size_t argc;
            char mnem[64];
            size_t mlen;

            while (*tok_end != '\0' && !isspace((unsigned char)*tok_end)) tok_end++;
            mlen = (size_t)(tok_end - p);
            if (mlen >= sizeof(mnem)) {
                free(line_buf);
                return asm_error(a, line_no, "token too long");
            }
            memcpy(mnem, p, mlen);
            mnem[mlen] = '\0';
            for (size_t c = 0; c < mlen; c++) mnem[c] = (char)tolower((unsigned char)mnem[c]);

            rest = tok_end;
            argc = split_comma_args(rest, args, 64);
            if (argc > 64) {
                free(line_buf);
                return asm_error(a, line_no, "too many arguments on line");
            }

            if (mnem[0] == '.') {
                /* 伪操作指令 */
                if (strcmp(mnem, ".text") == 0) {
                    int64_t addr = 0;
                    cur_sec = MINISYS_SEC_TEXT;
                    if (argc == 1) {
                        if (!parse_int64_literal(args[0], &addr) || addr < 0 || addr > UINT32_MAX) {
                            free(line_buf);
                            return asm_error(a, line_no, "invalid .text base address");
                        }
                        a->text_base = (uint32_t)addr;
                        a->text_base_explicit = true;
                    } else if (argc > 1) {
                        free(line_buf);
                        return asm_error(a, line_no, "too many operands to .text");
                    }
                } else if (strcmp(mnem, ".data") == 0) {
                    int64_t addr = 0;
                    cur_sec = MINISYS_SEC_DATA;
                    if (argc == 1) {
                        if (!parse_int64_literal(args[0], &addr) || addr < 0 || addr > UINT32_MAX) {
                            free(line_buf);
                            return asm_error(a, line_no, "invalid .data base address");
                        }
                        a->data_base = (uint32_t)addr;
                        a->data_base_explicit = true;
                    } else if (argc > 1) {
                        free(line_buf);
                        return asm_error(a, line_no, "too many operands to .data");
                    }
                } else if (strcmp(mnem, ".globl") == 0 || strcmp(mnem, ".global") == 0) {
                    size_t k;
                    if (argc == 0) {
                        free(line_buf);
                        return asm_error(a, line_no, ".globl requires at least one symbol");
                    }
                    for (k = 0; k < argc; k++) {
                        MinisysAsmSymbol *sym = ensure_symbol(a, args[k]);
                        if (sym == NULL) { free(line_buf); return asm_error(a, line_no, "out of memory"); }
                        sym->is_global = true;
                    }
                } else if (strcmp(mnem, ".option") == 0) {
                    if (argc != 1) {
                        free(line_buf);
                        return asm_error(a, line_no, "invalid .option directive");
                    }
                    if (strcmp(args[0], "rvc") == 0) cur_rvc = true;
                    else if (strcmp(args[0], "norvc") == 0) cur_rvc = false;
                    else {
                        (void)asm_error(a, line_no, "unsupported .option '%s'", args[0]);
                        free(line_buf);
                        return false;
                    }
                } else if (strcmp(mnem, ".org") == 0) {
                    int64_t target = 0;
                    AsmItem oit;
                    if (argc != 1 || !parse_int64_literal(args[0], &target) ||
                        target < 0 || target > 0x00100000) {
                        free(line_buf);
                        return asm_error(a, line_no, "invalid .org offset");
                    }
                    memset(&oit, 0, sizeof(oit));
                    oit.kind = ITEM_ORG;
                    oit.section = cur_sec;
                    oit.line = line_no;
                    oit.u32_arg = (uint32_t)target;
                    if (!item_list_push(list, &oit)) { free(line_buf); return asm_error(a, line_no, "out of memory"); }
                } else if (strcmp(mnem, ".align") == 0 || strcmp(mnem, ".balign") == 0) {
                    int64_t v = 0;
                    uint32_t align_bytes;
                    AsmItem ait;
                    if (argc != 1 || !parse_int64_literal(args[0], &v) || v < 0) {
                        free(line_buf);
                        return asm_error(a, line_no, "invalid alignment directive");
                    }
                    if (mnem[1] == 'a') {
                        if (v > 16) { free(line_buf); return asm_error(a, line_no, ".align power too large"); }
                        align_bytes = 1u << (unsigned)v;
                    } else {
                        if (v == 0 || (v & (v - 1)) != 0 || v > 65536) {
                            free(line_buf);
                            return asm_error(a, line_no, ".balign requires power-of-two bytes");
                        }
                        align_bytes = (uint32_t)v;
                    }
                    memset(&ait, 0, sizeof(ait));
                    ait.kind = ITEM_ALIGN;
                    ait.section = cur_sec;
                    ait.line = line_no;
                    ait.u32_arg = align_bytes;
                    if (!item_list_push(list, &ait)) { free(line_buf); return asm_error(a, line_no, "out of memory"); }
                } else if (strcmp(mnem, ".space") == 0 || strcmp(mnem, ".zero") == 0) {
                    int64_t n = 0;
                    AsmItem sit;
                    if (argc != 1 || !parse_int64_literal(args[0], &n) || n < 0 || n > 0x00100000) {
                        free(line_buf);
                        return asm_error(a, line_no, "invalid .space byte count");
                    }
                    memset(&sit, 0, sizeof(sit));
                    sit.kind = ITEM_SPACE;
                    sit.section = cur_sec;
                    sit.line = line_no;
                    sit.u32_arg = (uint32_t)n;
                    if (!item_list_push(list, &sit)) { free(line_buf); return asm_error(a, line_no, "out of memory"); }
                } else if (strcmp(mnem, ".word") == 0 || strcmp(mnem, ".half") == 0 ||
                           strcmp(mnem, ".byte") == 0) {
                    uint32_t w = mnem[1] == 'w' ? 4u : (mnem[1] == 'h' ? 2u : 1u);
                    size_t k;
                    if (argc == 0) {
                        free(line_buf);
                        return asm_error(a, line_no, "%s requires at least one value", mnem);
                    }
                    for (k = 0; k < argc; k++) {
                        AsmItem dit;
                        memset(&dit, 0, sizeof(dit));
                        dit.kind = ITEM_DATA_VALUE;
                        dit.section = cur_sec;
                        dit.line = line_no;
                        dit.u32_arg = w;
                        if (!parse_expr_spec(args[k], &dit.expr)) {
                            (void)asm_error(a, line_no, "invalid value '%s' in %s", args[k], mnem);
                            free(line_buf);
                            return false;
                        }
                        if (!item_list_push(list, &dit)) { free(line_buf); return asm_error(a, line_no, "out of memory"); }
                    }
                } else if (strcmp(mnem, ".asciz") == 0 || strcmp(mnem, ".string") == 0 ||
                           strcmp(mnem, ".ascii") == 0) {
                    AsmItem bit;
                    bool nul = (strcmp(mnem, ".ascii") != 0);
                    if (argc != 1) {
                        free(line_buf);
                        return asm_error(a, line_no, "%s expects one string literal", mnem);
                    }
                    memset(&bit, 0, sizeof(bit));
                    bit.kind = ITEM_BYTES;
                    bit.section = cur_sec;
                    bit.line = line_no;
                    if (!parse_string_literal(args[0], &bit.raw_bytes, &bit.raw_len, nul)) {
                        free(line_buf);
                        return asm_error(a, line_no, "malformed string literal in %s", mnem);
                    }
                    if (!item_list_push(list, &bit)) {
                        free(bit.raw_bytes);
                        free(line_buf);
                        return asm_error(a, line_no, "out of memory");
                    }
                } else {
                    free(line_buf);
                    return asm_error(a, line_no, "unknown assembler directive '%s'", mnem);
                }
            } else {
                if (!parse_instruction(a, list, cur_sec, line_no, cur_rvc, mnem, args, argc)) {
                    free(line_buf);
                    return false;
                }
            }
        }

        free(line_buf);
        if (eol == NULL) break;
        cursor = eol + 1;
        line_no++;
    }
    return true;
}

/* ---------- Pass 1：单调不动点布局与松弛 ---------- */
static bool layout_and_relax(MinisysAssembler *a, AsmItemList *list)
{
    bool changed = true;
    size_t iter = 0;

    while (changed && iter < list->count + 8) {
        uint32_t sec_off[2] = {0, 0};
        size_t i;
        changed = false;
        iter++;

        /* 1. 按当前条目尺寸计算所有偏移与标签地址 */
        for (i = 0; i < list->count; i++) {
            AsmItem *it = &list->items[i];
            uint32_t *cur = &sec_off[it->section];
            it->offset = *cur;

            switch (it->kind) {
            case ITEM_LABEL: {
                MinisysAsmSymbol *sym = find_symbol_mut(a, it->label);
                uint32_t base = (it->section == MINISYS_SEC_TEXT) ? a->text_base : a->data_base;
                if (sym != NULL) {
                    if (sym->offset != *cur || sym->address != base + *cur) {
                        sym->offset = *cur;
                        sym->address = base + *cur;
                        changed = true;
                    }
                }
                it->byte_size = 0;
                break;
            }
            case ITEM_ORG:
                if (it->u32_arg < *cur) {
                    return asm_error(a, it->line, ".org 0x%X moves backwards from 0x%X",
                                     it->u32_arg, *cur);
                }
                if (it->section == MINISYS_SEC_TEXT && ((it->u32_arg - *cur) & 1u) != 0) {
                    return asm_error(a, it->line, ".org in .text must maintain 2-byte alignment");
                }
                it->byte_size = it->u32_arg - *cur;
                *cur = it->u32_arg;
                break;
            case ITEM_ALIGN: {
                uint32_t aligned = (*cur + it->u32_arg - 1u) & ~(it->u32_arg - 1u);
                if (it->section == MINISYS_SEC_TEXT && ((aligned - *cur) & 1u) != 0) {
                    return asm_error(a, it->line, "odd byte alignment padding in .text");
                }
                it->byte_size = aligned - *cur;
                *cur = aligned;
                break;
            }
            case ITEM_SPACE:
                it->byte_size = it->u32_arg;
                *cur += it->byte_size;
                break;
            case ITEM_DATA_VALUE:
                it->byte_size = it->u32_arg;
                *cur += it->byte_size;
                break;
            case ITEM_BYTES:
                it->byte_size = (uint32_t)it->raw_len;
                *cur += it->byte_size;
                break;
            case ITEM_INSN: {
                uint16_t dummy_ci = 0;
                uint32_t cur_pc = a->text_base + *cur;
                uint32_t sz = 4;
                if (it->force_far_jump) {
                    sz = 8; /* B 远跳 (beq+jal) 或 J 远调 (auipc+jalr) */
                } else if (try_encode_rvc(a, it, cur_pc, false, &dummy_ci)) {
                    sz = 2;
                }
                if (it->byte_size != sz) {
                    it->byte_size = sz;
                    changed = true;
                }
                *cur += sz;
                break;
            }
            }
        }

        /* 2. 使用已更新的符号地址校验 RVC 分支及 32 位近分支是否超界，超界则单调加宽 */
        for (i = 0; i < list->count; i++) {
            AsmItem *it = &list->items[i];
            uint32_t cur_pc;
            uint16_t dummy_ci = 0;
            bool known = false;
            int64_t val = 0;

            if (it->kind != ITEM_INSN) continue;
            cur_pc = a->text_base + it->offset;
            (void)resolve_expr_value(a, &it->expr, &known, &val);
            if (!known && it->expr.has_symbol) {
                return asm_error(a, it->line, "undefined symbol '%s'", it->expr.symbol);
            }

            if (it->byte_size == 2 && !try_encode_rvc(a, it, cur_pc, true, &dummy_ci)) {
                it->force_32bit = true;
                changed = true;
            } else if (!it->force_far_jump && it->ikind == INSN_B) {
                int64_t rel = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
                if (rel < -4096 || rel > 4094) {
                    it->force_32bit = true;
                    it->force_far_jump = true;
                    changed = true;
                }
            } else if (!it->force_far_jump && it->ikind == INSN_J) {
                int64_t rel = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
                if (rel < -1048576 || rel > 1048574) {
                    it->force_32bit = true;
                    it->force_far_jump = true;
                    changed = true;
                }
            }
        }
    }
    return true;
}

/* ---------- Pass 2：最终机器码与数据字节流发射 ---------- */
static bool emit_padding(MinisysAssembler *a, MinisysAsmSection sec, uint32_t count)
{
    uint8_t **buf = sec == MINISYS_SEC_TEXT ? &a->text_bytes : &a->data_bytes;
    size_t *sz    = sec == MINISYS_SEC_TEXT ? &a->text_size  : &a->data_size;
    size_t *cap   = sec == MINISYS_SEC_TEXT ? &a->text_capacity : &a->data_capacity;

    if (sec == MINISYS_SEC_DATA) {
        while (count-- > 0) {
            uint8_t z = 0;
            if (!buf_append_bytes(buf, sz, cap, &z, 1)) return false;
        }
        return true;
    }

    while (count > 0) {
        if (count >= 4 && (*sz % 4u) == 0) {
            if (!buf_append_u32_le(buf, sz, cap, 0x00000013u)) return false;
            count -= 4;
        } else {
            if (!buf_append_u16_le(buf, sz, cap, 0x0001u)) return false; /* c.nop */
            count -= 2;
        }
    }
    return true;
}

static bool encode_all_items(MinisysAssembler *a, const AsmItemList *list)
{
    size_t i;
    for (i = 0; i < list->count; i++) {
        const AsmItem *it = &list->items[i];
        uint8_t **buf = it->section == MINISYS_SEC_TEXT ? &a->text_bytes : &a->data_bytes;
        size_t *sz    = it->section == MINISYS_SEC_TEXT ? &a->text_size  : &a->data_size;
        size_t *cap   = it->section == MINISYS_SEC_TEXT ? &a->text_capacity : &a->data_capacity;

        switch (it->kind) {
        case ITEM_LABEL:
            break;
        case ITEM_ORG:
        case ITEM_ALIGN:
        case ITEM_SPACE:
            if (!emit_padding(a, it->section, it->byte_size))
                return asm_error(a, it->line, "out of memory");
            break;
        case ITEM_BYTES:
            if (!buf_append_bytes(buf, sz, cap, it->raw_bytes, it->raw_len))
                return asm_error(a, it->line, "out of memory");
            break;
        case ITEM_DATA_VALUE: {
            bool known = false;
            int64_t val = 0;
            (void)resolve_expr_value(a, &it->expr, &known, &val);
            if (!known) return asm_error(a, it->line, "undefined symbol '%s'", it->expr.symbol);
            if (it->u32_arg == 1) {
                uint8_t b = (uint8_t)((uint64_t)val & 0xFFu);
                if (!buf_append_bytes(buf, sz, cap, &b, 1)) return asm_error(a, it->line, "out of memory");
            } else if (it->u32_arg == 2) {
                if (!buf_append_u16_le(buf, sz, cap, (uint16_t)((uint64_t)val & 0xFFFFu)))
                    return asm_error(a, it->line, "out of memory");
            } else {
                if (!buf_append_u32_le(buf, sz, cap, (uint32_t)((uint64_t)val & 0xFFFFFFFFu)))
                    return asm_error(a, it->line, "out of memory");
            }
            break;
        }
        case ITEM_INSN: {
            uint32_t cur_pc = a->text_base + it->offset;
            uint16_t ci = 0;
            bool known = false;
            int64_t val = 0;
            uint32_t word = 0;

            (void)resolve_expr_value(a, &it->expr, &known, &val);
            if (!known) return asm_error(a, it->line, "undefined symbol '%s'", it->expr.symbol);

            if (it->byte_size == 2) {
                if (!try_encode_rvc(a, it, cur_pc, true, &ci))
                    return asm_error(a, it->line, "internal RVC sizing mismatch");
                if (!buf_append_u16_le(buf, sz, cap, ci))
                    return asm_error(a, it->line, "out of memory");
                a->compressed_inst_count++;
                break;
            }

            if (it->force_far_jump) {
                int64_t rel;
                if (it->ikind == INSN_B) {
                    /* b<!cond> rs1, rs2, +8; jal zero, target */
                    uint8_t inv_f3 = it->funct3 ^ 1u;
                    uint32_t w1 = enc_b(8, it->rs2, it->rs1, inv_f3, 0x63);
                    uint32_t w2;
                    rel = it->expr.has_symbol ? (val - (int64_t)(cur_pc + 4u)) : (val - 4);
                    if ((rel & 1) != 0 || rel < -1048576 || rel > 1048574)
                        return asm_error(a, it->line, "far branch target out of +-1MB range");
                    w2 = enc_j((int32_t)rel, 0, 0x6F);
                    if (!buf_append_u32_le(buf, sz, cap, w1) ||
                        !buf_append_u32_le(buf, sz, cap, w2))
                        return asm_error(a, it->line, "out of memory");
                    a->full32_inst_count += 2;
                    break;
                }
                if (it->ikind == INSN_J) {
                    /* auipc t6/rd, hi20; jalr rd, lo12(t6/rd) */
                    int scratch = (it->rd == 0) ? 31 : it->rd;
                    int64_t delta = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
                    uint32_t u = (uint32_t)((uint64_t)delta & UINT64_C(0xFFFFFFFF));
                    int32_t lo = (int32_t)(u & 0xFFFu);
                    uint32_t hi;
                    if (lo >= 0x800) lo -= 0x1000;
                    hi = ((u - (uint32_t)lo) >> 12) & 0xFFFFFu;
                    if (!buf_append_u32_le(buf, sz, cap, enc_u(hi, scratch, 0x17)) ||
                        !buf_append_u32_le(buf, sz, cap, enc_i(lo, scratch, 0, it->rd, 0x67)))
                        return asm_error(a, it->line, "out of memory");
                    a->full32_inst_count += 2;
                    break;
                }
            }

            switch (it->ikind) {
            case INSN_R:
                word = enc_r(it->funct7, it->rs2, it->rs1, it->funct3, it->rd, it->opcode);
                break;
            case INSN_I:
                if (val < -2048 || val > 2047)
                    return asm_error(a, it->line, "12-bit signed immediate out of range (%" PRId64 ")", val);
                word = enc_i((int32_t)val, it->rs1, it->funct3, it->rd, it->opcode);
                break;
            case INSN_SHIFT_I:
                if (val < 0 || val > 31)
                    return asm_error(a, it->line, "shift amount out of range 0..31 (%" PRId64 ")", val);
                word = enc_r(it->funct7, (int)val, it->rs1, it->funct3, it->rd, 0x13);
                break;
            case INSN_S:
                if (val < -2048 || val > 2047)
                    return asm_error(a, it->line, "store 12-bit offset out of range (%" PRId64 ")", val);
                word = enc_s((int32_t)val, it->rs2, it->rs1, it->funct3, it->opcode);
                break;
            case INSN_B: {
                int64_t rel = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
                if ((rel & 1) != 0 || rel < -4096 || rel > 4094)
                    return asm_error(a, it->line, "branch offset out of range (%" PRId64 ")", rel);
                word = enc_b((int32_t)rel, it->rs2, it->rs1, it->funct3, it->opcode);
                break;
            }
            case INSN_U:
                if (val < -524288 || val > 1048575)
                    return asm_error(a, it->line, "20-bit upper immediate out of range (%" PRId64 ")", val);
                word = enc_u((uint32_t)((uint64_t)val & 0xFFFFFu), it->rd, it->opcode);
                break;
            case INSN_J: {
                int64_t rel = it->expr.has_symbol ? (val - (int64_t)cur_pc) : val;
                if ((rel & 1) != 0 || rel < -1048576 || rel > 1048574)
                    return asm_error(a, it->line, "jal offset out of range (%" PRId64 ")", rel);
                word = enc_j((int32_t)rel, it->rd, it->opcode);
                break;
            }
            case INSN_SYSTEM:
                word = it->u32_arg;
                break;
            case INSN_CSR_R:
                word = enc_i((int32_t)it->u32_arg, it->rs1, it->funct3, it->rd, 0x73);
                break;
            case INSN_CSR_I:
                word = enc_i((int32_t)it->u32_arg, it->rs1, it->funct3, it->rd, 0x73);
                break;
            }
            if (!buf_append_u32_le(buf, sz, cap, word))
                return asm_error(a, it->line, "out of memory");
            a->full32_inst_count++;
            break;
        }
        }
    }

    /* 若启用 RVC 后 .text 总字节数为 4N+2，在末尾补一条 2 字节 c.nop (0x0001) 对齐到 32 位字边界 */
    if ((a->text_size % 4u) == 2u) {
        if (!buf_append_u16_le(&a->text_bytes, &a->text_size, &a->text_capacity, 0x0001u))
            return asm_error(a, 0, "out of memory");
    } else if ((a->text_size % 4u) != 0u) {
        return asm_error(a, 0, ".text size is not halfword aligned");
    }
    return true;
}

/* ---------- 公开接口 ---------- */
void minisys_assembler_init(MinisysAssembler *assembler,
                            uint32_t text_base, uint32_t data_base)
{
    if (assembler == NULL) return;
    memset(assembler, 0, sizeof(*assembler));
    assembler->text_base = text_base;
    assembler->data_base = data_base;
}

void minisys_assembler_set_rvc(MinisysAssembler *assembler, bool enable_rvc)
{
    if (assembler != NULL) assembler->enable_rvc = enable_rvc;
}

void minisys_assembler_destroy(MinisysAssembler *assembler)
{
    size_t i;
    if (assembler == NULL) return;
    free(assembler->text_bytes);
    free(assembler->data_bytes);
    for (i = 0; i < assembler->symbol_count; i++) free(assembler->symbols[i].name);
    free(assembler->symbols);
    memset(assembler, 0, sizeof(*assembler));
}

const char *minisys_assembler_error(const MinisysAssembler *assembler)
{
    if (assembler == NULL || assembler->error_message[0] == '\0') return "unknown error";
    return assembler->error_message;
}

bool minisys_assemble_string(MinisysAssembler *assembler, const char *source)
{
    AsmItemList list;
    bool ok;
    if (assembler == NULL || source == NULL) return false;
    memset(&list, 0, sizeof(list));

    ok = parse_assembly_lines(assembler, source, &list) &&
         layout_and_relax(assembler, &list) &&
         encode_all_items(assembler, &list);

    item_list_destroy(&list);
    return ok;
}

bool minisys_assembler_write_binary(const MinisysAssembler *assembler, FILE *stream)
{
    if (assembler == NULL || stream == NULL) return false;
    if (assembler->text_size > 0 &&
        fwrite(assembler->text_bytes, 1, assembler->text_size, stream) != assembler->text_size)
        return false;
    if (assembler->data_size > 0 &&
        fwrite(assembler->data_bytes, 1, assembler->data_size, stream) != assembler->data_size)
        return false;
    return true;
}

bool minisys_assembler_write_hex_dump(const MinisysAssembler *assembler, FILE *stream)
{
    size_t i;
    if (assembler == NULL || stream == NULL) return false;
    if (fprintf(stream, "# .text base=0x%08" PRIX32 " bytes=%zu (rvc16=%zu, rv32=%zu)\n",
                assembler->text_base, assembler->text_size,
                assembler->compressed_inst_count, assembler->full32_inst_count) < 0)
        return false;
    for (i = 0; i + 4 <= assembler->text_size; i += 4) {
        uint32_t w = (uint32_t)assembler->text_bytes[i] |
                     ((uint32_t)assembler->text_bytes[i + 1] << 8) |
                     ((uint32_t)assembler->text_bytes[i + 2] << 16) |
                     ((uint32_t)assembler->text_bytes[i + 3] << 24);
        if (fprintf(stream, "%08" PRIX32 ": %08" PRIX32 "\n",
                    assembler->text_base + (uint32_t)i, w) < 0)
            return false;
    }
    if (assembler->data_size > 0) {
        if (fprintf(stream, "# .data base=0x%08" PRIX32 " bytes=%zu\n",
                    assembler->data_base, assembler->data_size) < 0)
            return false;
        for (i = 0; i < assembler->data_size; i += 4) {
            uint32_t w = 0;
            size_t b;
            for (b = 0; b < 4 && i + b < assembler->data_size; b++) {
                w |= ((uint32_t)assembler->data_bytes[i + b]) << (8u * b);
            }
            if (fprintf(stream, "%08" PRIX32 ": %08" PRIX32 "\n",
                        assembler->data_base + (uint32_t)i, w) < 0)
                return false;
        }
    }
    return true;
}

bool minisys_assembler_write_symbol_table(const MinisysAssembler *assembler, FILE *stream)
{
    size_t i;
    if (assembler == NULL || stream == NULL) return false;
    for (i = 0; i < assembler->symbol_count; i++) {
        const MinisysAsmSymbol *s = &assembler->symbols[i];
        if (fprintf(stream, "%s %s 0x%08" PRIX32 " %s\n",
                    s->section == MINISYS_SEC_TEXT ? "TEXT" : "DATA",
                    s->is_global ? "GLOBAL" : "LOCAL",
                    s->address, s->name) < 0)
            return false;
    }
    return true;
}

bool minisys_write_assembly_metadata(FILE *stream, const MinisysAssembler *assembler)
{
    LinkerMetadata meta;
    uint32_t csum = UINT32_C(2166136261);
    size_t i;
    if (stream == NULL || assembler == NULL) return false;
    for (i = 0; i < assembler->text_size; i++) {
        csum ^= assembler->text_bytes[i];
        csum *= UINT32_C(16777619);
    }
    for (i = 0; i < assembler->data_size; i++) {
        csum ^= assembler->data_bytes[i];
        csum *= UINT32_C(16777619);
    }
    meta.text_bytes = assembler->text_size;
    meta.data_bytes = assembler->data_size;
    meta.text_base  = assembler->text_base;
    meta.data_base  = assembler->data_base;
    meta.checksum   = csum;
    return linker_metadata_write(stream, &meta);
}
