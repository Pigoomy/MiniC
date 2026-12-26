/**
 * MiniC 机器无关 TTAC 局部优化器实现
 *
 * 按课程《05_TTAC局部优化》架构实现五项可独立组合的机器无关局部优化：
 *   1. 局部标量存储前向传播（TTAC_OPT_MEM_FORWARD）
 *   2. 精确 32 位补码常量折叠与代数/移位强度削弱（TTAC_OPT_CONST_FOLD）
 *   3. 复制传播（TTAC_OPT_COPY_PROP）
 *   4. 基于带类型局部值编号的公共子表达式消除（TTAC_OPT_CSE）
 *   5. 保持可观察副作用与动态除零安全的迭代死代码消除（TTAC_OPT_DCE）
 */
#include "ttac_opt.h"
#include "ttac_validate.h"
#include <stdlib.h>
#include <string.h>

/* ---------- 优化开关解析与统计打印 ---------- */
bool ttac_parse_opt_flags(const char *spec, unsigned *flags_out)
{
    unsigned flags = 0;
    const char *cursor;

    if (spec == NULL || flags_out == NULL || spec[0] == '\0') return false;
    cursor = spec;
    while (*cursor != '\0') {
        const char *comma = strchr(cursor, ',');
        size_t len = comma != NULL ? (size_t)(comma - cursor) : strlen(cursor);
        if (len == 0) return false;

        if (len == 3 && strncmp(cursor, "all", 3) == 0) {
            flags |= TTAC_OPT_ALL;
        } else if (len == 4 && strncmp(cursor, "none", 4) == 0) {
            flags = TTAC_OPT_NONE;
        } else if (len == 11 && strncmp(cursor, "mem-forward", 11) == 0) {
            flags |= TTAC_OPT_MEM_FORWARD;
        } else if (len == 10 && strncmp(cursor, "const-fold", 10) == 0) {
            flags |= TTAC_OPT_CONST_FOLD;
        } else if (len == 9 && strncmp(cursor, "copy-prop", 9) == 0) {
            flags |= TTAC_OPT_COPY_PROP;
        } else if (len == 3 && strncmp(cursor, "cse", 3) == 0) {
            flags |= TTAC_OPT_CSE;
        } else if (len == 3 && strncmp(cursor, "dce", 3) == 0) {
            flags |= TTAC_OPT_DCE;
        } else {
            return false;
        }

        if (comma == NULL) break;
        cursor = comma + 1;
        if (*cursor == '\0') return false;
    }

    *flags_out = flags;
    return true;
}

bool ttac_opt_stats_print(FILE *stream, const TtacOptStats *stats)
{
    if (stream == NULL || stats == NULL) return false;
    return fprintf(stream,
                   "; ttac-opt: rounds=%zu mem_forward=%zu const_fold=%zu "
                   "algebraic=%zu copy_prop=%zu cse=%zu dce=%zu\n",
                   stats->rounds, stats->mem_forwarded, stats->const_folded,
                   stats->algebraic_simplified, stats->copies_propagated,
                   stats->cse_eliminated, stats->dce_removed) >= 0;
}

/* ---------- 密集值编号分配（兼容手工构造的 IR） ---------- */
typedef struct ValueNameSlot {
    const char *name;
    uint32_t id;
} ValueNameSlot;

static bool lookup_value_id(const ValueNameSlot *slots, size_t count,
                            const char *name, uint32_t *id_out)
{
    size_t i;
    for (i = 0; i < count; i++) {
        if (strcmp(slots[i].name, name) == 0) {
            *id_out = slots[i].id;
            return true;
        }
    }
    return false;
}

static bool assign_dense_value_ids(TtacFunction *func, size_t *value_count_out)
{
    ValueNameSlot *slots = NULL;
    size_t total_cap = func->param_count + 1;
    size_t count = 0;
    TtacParam *param;
    TtacBlock *block;

    for (block = func->blocks; block != NULL; block = block->next) {
        total_cap += block->inst_count;
    }
    slots = calloc(total_cap, sizeof(*slots));
    if (slots == NULL) return false;

    for (param = func->params; param != NULL; param = param->next) {
        param->value_id = (uint32_t)count;
        slots[count] = (ValueNameSlot){param->name, (uint32_t)count};
        count++;
    }
    for (block = func->blocks; block != NULL; block = block->next) {
        TtacInst *inst;
        for (inst = block->first_inst; inst != NULL; inst = inst->next) {
            if (inst->result.kind == TTAC_OPERAND_TEMP) {
                inst->result.value_id = (uint32_t)count;
                slots[count] = (ValueNameSlot){inst->result.name, (uint32_t)count};
                count++;
            }
        }
    }
    for (block = func->blocks; block != NULL; block = block->next) {
        TtacInst *inst;
        for (inst = block->first_inst; inst != NULL; inst = inst->next) {
            uint32_t k;
            for (k = 0; k < inst->operand_count; k++) {
                if (inst->operands[k].kind == TTAC_OPERAND_TEMP ||
                    inst->operands[k].kind == TTAC_OPERAND_PARAM) {
                    uint32_t resolved_id = 0;
                    if (!lookup_value_id(slots, count, inst->operands[k].name, &resolved_id)) {
                        free(slots);
                        return false;
                    }
                    inst->operands[k].value_id = resolved_id;
                }
            }
        }
    }

    func->next_value_id = (uint32_t)count;
    *value_count_out = count;
    free(slots);
    return true;
}

static TtacOperand resolve_operand(TtacOperand op, const TtacOperand *repl, size_t repl_count)
{
    size_t guard = 0;
    while ((op.kind == TTAC_OPERAND_TEMP || op.kind == TTAC_OPERAND_PARAM) &&
           op.value_id < repl_count &&
           repl[op.value_id].kind != TTAC_OPERAND_NONE &&
           guard < repl_count) {
        op = repl[op.value_id];
        guard++;
    }
    return op;
}

/* ---------- 精确 32 位补码常量折叠与安全代数化简 ---------- */
static int64_t signed_i32_bits(uint32_t bits)
{
    return bits <= (uint32_t)INT32_MAX
        ? (int64_t)bits
        : (int64_t)bits - INT64_C(4294967296);
}

static bool is_power_of_two_pos_i32(uint32_t bits, uint32_t *shift_out)
{
    uint32_t s;
    /* 仅对 2^1 .. 2^30（正 2 的幂）做强度削弱；1 已由乘 1 恒等式直接消除。 */
    if (bits < 2u || bits >= UINT32_C(0x80000000) || (bits & (bits - 1u)) != 0)
        return false;
    s = 0;
    while ((bits >> s) != 1u) s++;
    *shift_out = s;
    return true;
}

static bool try_fold_constant_inst(const TtacInst *inst, TtacOperand *folded_out)
{
    switch (inst->opcode) {
    case TTAC_OP_COPY:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            *folded_out = inst->operands[0];
            return true;
        }
        return false;

    case TTAC_OP_SEXT:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            int64_t val = ttac_const_canonical_value(inst->src_type, inst->operands[0].const_value);
            *folded_out = ttac_operand_const(inst->op_type, val);
            return true;
        }
        return false;

    case TTAC_OP_ZEXT:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            uint32_t bits = ttac_const_bits(inst->src_type, inst->operands[0].const_value);
            *folded_out = ttac_operand_const_bits(inst->op_type, bits);
            return true;
        }
        return false;

    case TTAC_OP_TRUNC:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            uint32_t bits = ttac_const_bits(inst->src_type, inst->operands[0].const_value);
            *folded_out = ttac_operand_const_bits(inst->op_type, bits);
            return true;
        }
        return false;

    case TTAC_OP_NEG:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            uint32_t bits = ttac_const_bits(ttac_type_i32(), inst->operands[0].const_value);
            *folded_out = ttac_operand_const_bits(ttac_type_i32(), UINT32_C(0) - bits);
            return true;
        }
        return false;

    case TTAC_OP_NOT:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            uint32_t bits = ttac_const_bits(ttac_type_i32(), inst->operands[0].const_value);
            *folded_out = ttac_operand_const_bits(ttac_type_i32(), ~bits);
            return true;
        }
        return false;

    case TTAC_OP_TRUTH:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            uint32_t bits = ttac_const_bits(ttac_type_i32(), inst->operands[0].const_value);
            *folded_out = ttac_operand_const(ttac_type_i1(), bits != 0 ? 1 : 0);
            return true;
        }
        return false;

    case TTAC_OP_LNOT:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
            uint32_t bits = ttac_const_bits(ttac_type_i1(), inst->operands[0].const_value);
            *folded_out = ttac_operand_const(ttac_type_i1(), (bits & 1u) == 0 ? 1 : 0);
            return true;
        }
        return false;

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
    case TTAC_OP_LSHR:
    case TTAC_OP_ICMP:
        if (inst->operands[0].kind == TTAC_OPERAND_CONST &&
            inst->operands[1].kind == TTAC_OPERAND_CONST) {
            uint32_t a = ttac_const_bits(ttac_type_i32(), inst->operands[0].const_value);
            uint32_t b = ttac_const_bits(ttac_type_i32(), inst->operands[1].const_value);
            int64_t sa = signed_i32_bits(a);
            int64_t sb = signed_i32_bits(b);
            uint32_t sh = b & 31u;
            uint32_t res = 0;

            if ((inst->opcode == TTAC_OP_SDIV || inst->opcode == TTAC_OP_SREM) &&
                (b == 0u || (a == UINT32_C(0x80000000) && b == UINT32_C(0xFFFFFFFF)))) {
                return false;
            }

            switch (inst->opcode) {
            case TTAC_OP_ADD: res = (uint32_t)((uint64_t)a + b); break;
            case TTAC_OP_SUB: res = (uint32_t)((uint64_t)a - b); break;
            case TTAC_OP_MUL: res = (uint32_t)((uint64_t)a * b); break;
            case TTAC_OP_SDIV: res = (uint32_t)(sa / sb); break;
            case TTAC_OP_SREM: res = (uint32_t)(sa % sb); break;
            case TTAC_OP_AND: res = a & b; break;
            case TTAC_OP_OR: res = a | b; break;
            case TTAC_OP_XOR: res = a ^ b; break;
            case TTAC_OP_SHL: res = (uint32_t)((uint64_t)a << sh); break;
            case TTAC_OP_LSHR: res = a >> sh; break;
            case TTAC_OP_ASHR:
                res = (sh == 0u || (a & UINT32_C(0x80000000)) == 0)
                    ? (a >> sh)
                    : ((a >> sh) | (UINT32_MAX << (32u - sh)));
                break;
            case TTAC_OP_ICMP: {
                bool cond = false;
                switch (inst->cmp_pred) {
                case TTAC_CMP_EQ: cond = (a == b); break;
                case TTAC_CMP_NE: cond = (a != b); break;
                case TTAC_CMP_SLT: cond = (sa < sb); break;
                case TTAC_CMP_SLE: cond = (sa <= sb); break;
                case TTAC_CMP_SGT: cond = (sa > sb); break;
                case TTAC_CMP_SGE: cond = (sa >= sb); break;
                }
                *folded_out = ttac_operand_const(ttac_type_i1(), cond ? 1 : 0);
                return true;
            }
            default:
                return false;
            }
            *folded_out = ttac_operand_const_bits(ttac_type_i32(), res);
            return true;
        }
        return false;

    default:
        return false;
    }
}

/* 代数恒等式与乘 2^k 移位强度削弱：返回 true 表示结果已被 replacement_out 直接替代。 */
static bool try_simplify_algebraic(TtacInst *inst, TtacOperand *replacement_out,
                                   bool *mutated_in_place)
{
    TtacOperand lhs = inst->operands[0];
    TtacOperand rhs = inst->operands[1];
    bool lhs_const = (lhs.kind == TTAC_OPERAND_CONST);
    bool rhs_const = (rhs.kind == TTAC_OPERAND_CONST);
    uint32_t lb = lhs_const ? ttac_const_bits(lhs.type, lhs.const_value) : 0;
    uint32_t rb = rhs_const ? ttac_const_bits(rhs.type, rhs.const_value) : 0;

    *mutated_in_place = false;

    switch (inst->opcode) {
    case TTAC_OP_ADD:
        if (rhs_const && rb == 0u) { *replacement_out = lhs; return true; }
        if (lhs_const && lb == 0u) { *replacement_out = rhs; return true; }
        return false;

    case TTAC_OP_SUB:
        if (rhs_const && rb == 0u) { *replacement_out = lhs; return true; }
        if (ttac_operand_equal(lhs, rhs)) {
            *replacement_out = ttac_operand_const(ttac_type_i32(), 0);
            return true;
        }
        return false;

    case TTAC_OP_MUL: {
        uint32_t shift = 0;
        if ((rhs_const && rb == 0u) || (lhs_const && lb == 0u)) {
            *replacement_out = ttac_operand_const(ttac_type_i32(), 0);
            return true;
        }
        if (rhs_const && rb == 1u) { *replacement_out = lhs; return true; }
        if (lhs_const && lb == 1u) { *replacement_out = rhs; return true; }
        if (rhs_const && is_power_of_two_pos_i32(rb, &shift)) {
            inst->opcode = TTAC_OP_SHL;
            inst->operands[0] = lhs;
            inst->operands[1] = ttac_operand_const(ttac_type_i32(), (int64_t)shift);
            *mutated_in_place = true;
            return false;
        }
        if (lhs_const && is_power_of_two_pos_i32(lb, &shift)) {
            inst->opcode = TTAC_OP_SHL;
            inst->operands[0] = rhs;
            inst->operands[1] = ttac_operand_const(ttac_type_i32(), (int64_t)shift);
            *mutated_in_place = true;
            return false;
        }
        return false;
    }

    case TTAC_OP_SDIV:
        if (rhs_const && rb == 1u) { *replacement_out = lhs; return true; }
        return false;

    case TTAC_OP_SREM:
        if (rhs_const && rb == 1u) {
            *replacement_out = ttac_operand_const(ttac_type_i32(), 0);
            return true;
        }
        return false;

    case TTAC_OP_AND:
        if ((rhs_const && rb == 0u) || (lhs_const && lb == 0u)) {
            *replacement_out = ttac_operand_const(ttac_type_i32(), 0);
            return true;
        }
        if (rhs_const && rb == UINT32_MAX) { *replacement_out = lhs; return true; }
        if (lhs_const && lb == UINT32_MAX) { *replacement_out = rhs; return true; }
        if (ttac_operand_equal(lhs, rhs)) { *replacement_out = lhs; return true; }
        return false;

    case TTAC_OP_OR:
        if ((rhs_const && rb == UINT32_MAX) || (lhs_const && lb == UINT32_MAX)) {
            *replacement_out = ttac_operand_const(ttac_type_i32(), -1);
            return true;
        }
        if (rhs_const && rb == 0u) { *replacement_out = lhs; return true; }
        if (lhs_const && lb == 0u) { *replacement_out = rhs; return true; }
        if (ttac_operand_equal(lhs, rhs)) { *replacement_out = lhs; return true; }
        return false;

    case TTAC_OP_XOR:
        if (rhs_const && rb == 0u) { *replacement_out = lhs; return true; }
        if (lhs_const && lb == 0u) { *replacement_out = rhs; return true; }
        if (ttac_operand_equal(lhs, rhs)) {
            *replacement_out = ttac_operand_const(ttac_type_i32(), 0);
            return true;
        }
        return false;

    case TTAC_OP_SHL:
    case TTAC_OP_ASHR:
    case TTAC_OP_LSHR:
        if (rhs_const && (rb & 31u) == 0u) { *replacement_out = lhs; return true; }
        return false;

    case TTAC_OP_ICMP:
        if (ttac_operand_equal(lhs, rhs)) {
            bool equal_true = (inst->cmp_pred == TTAC_CMP_EQ ||
                               inst->cmp_pred == TTAC_CMP_SLE ||
                               inst->cmp_pred == TTAC_CMP_SGE);
            *replacement_out = ttac_operand_const(ttac_type_i1(), equal_true ? 1 : 0);
            return true;
        }
        return false;

    default:
        return false;
    }
}

/* ---------- 基本块内局部标量内存前向传播表 ---------- */
typedef struct LocalMemFact {
    const char *local_name;
    TtacType type;
    TtacOperand known_value;
} LocalMemFact;

static bool is_local_scalar_addr(TtacOperand addr)
{
    return addr.kind == TTAC_OPERAND_LOCAL_ADDR &&
           addr.type.kind == TTAC_TYPE_ADDR &&
           !addr.type.target_is_array &&
           ttac_type_is_integer(ttac_type_pointee(addr.type));
}

static void mem_fact_record(LocalMemFact *facts, size_t *count, size_t cap,
                            const char *local_name, TtacType type, TtacOperand value)
{
    size_t i;
    for (i = 0; i < *count; i++) {
        if (strcmp(facts[i].local_name, local_name) == 0) {
            facts[i].type = type;
            facts[i].known_value = value;
            return;
        }
    }
    if (*count < cap) {
        facts[*count] = (LocalMemFact){local_name, type, value};
        (*count)++;
    }
}

static bool mem_fact_lookup(const LocalMemFact *facts, size_t count,
                            const char *local_name, TtacType expected_type,
                            TtacOperand *value_out)
{
    size_t i;
    for (i = 0; i < count; i++) {
        if (strcmp(facts[i].local_name, local_name) == 0 &&
            ttac_type_equal(facts[i].type, expected_type)) {
            *value_out = facts[i].known_value;
            return true;
        }
    }
    return false;
}

/* ---------- 基本块内带类型局部值编号（LVN / CSE） ---------- */
typedef struct LvnOperandEntry {
    TtacOperand operand;
    uint32_t vn;
} LvnOperandEntry;

typedef struct LvnExprKey {
    TtacOpcode opcode;
    TtacCmpPred cmp_pred;
    TtacType op_type;
    TtacType src_type;
    TtacType res_type;
    uint32_t operand_count;
    uint32_t vns[2];
} LvnExprKey;

typedef struct LvnExprEntry {
    LvnExprKey key;
    TtacOperand leader;
} LvnExprEntry;

static uint32_t lvn_get_vn(LvnOperandEntry *entries, size_t *count, size_t cap,
                           TtacOperand operand, uint32_t *next_vn)
{
    size_t i;
    for (i = 0; i < *count; i++) {
        if (ttac_operand_equal(entries[i].operand, operand)) return entries[i].vn;
    }
    {
        uint32_t vn = (*next_vn)++;
        if (*count < cap) {
            entries[*count] = (LvnOperandEntry){operand, vn};
            (*count)++;
        }
        return vn;
    }
}

static bool is_safe_div_divisor(TtacOperand divisor)
{
    uint32_t bits;
    if (divisor.kind != TTAC_OPERAND_CONST) return false;
    bits = ttac_const_bits(ttac_type_i32(), divisor.const_value);
    return bits != 0u && bits != UINT32_C(0xFFFFFFFF);
}

static bool is_cse_eligible(const TtacInst *inst)
{
    if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count > 2) return false;
    switch (inst->opcode) {
    case TTAC_OP_SEXT:
    case TTAC_OP_ZEXT:
    case TTAC_OP_TRUNC:
    case TTAC_OP_NEG:
    case TTAC_OP_NOT:
    case TTAC_OP_ADD:
    case TTAC_OP_SUB:
    case TTAC_OP_MUL:
    case TTAC_OP_AND:
    case TTAC_OP_OR:
    case TTAC_OP_XOR:
    case TTAC_OP_SHL:
    case TTAC_OP_ASHR:
    case TTAC_OP_LSHR:
    case TTAC_OP_ICMP:
    case TTAC_OP_TRUTH:
    case TTAC_OP_LNOT:
    case TTAC_OP_INDEXADDR:
    case TTAC_OP_ARRAYDECAY:
        return true;
    case TTAC_OP_SDIV:
    case TTAC_OP_SREM:
        return is_safe_div_divisor(inst->operands[1]);
    default:
        return false;
    }
}

static LvnExprKey build_lvn_key(const TtacInst *inst,
                                LvnOperandEntry *op_entries, size_t *op_count,
                                size_t op_cap, uint32_t *next_vn)
{
    LvnExprKey key;
    uint32_t i;
    memset(&key, 0, sizeof(key));
    key.opcode = inst->opcode;
    key.cmp_pred = inst->cmp_pred;
    key.op_type = inst->op_type;
    key.src_type = inst->src_type;
    key.res_type = inst->result.type;
    key.operand_count = inst->operand_count;
    for (i = 0; i < inst->operand_count && i < 2; i++) {
        key.vns[i] = lvn_get_vn(op_entries, op_count, op_cap, inst->operands[i], next_vn);
    }

    /* 满足交换律的二元运算规范化子表达式编号顺序；大小比较支持方向对偶归一化。 */
    if (key.operand_count == 2) {
        bool commutative = (key.opcode == TTAC_OP_ADD || key.opcode == TTAC_OP_MUL ||
                            key.opcode == TTAC_OP_AND || key.opcode == TTAC_OP_OR ||
                            key.opcode == TTAC_OP_XOR ||
                            (key.opcode == TTAC_OP_ICMP &&
                             (key.cmp_pred == TTAC_CMP_EQ || key.cmp_pred == TTAC_CMP_NE)));
        if (commutative && key.vns[0] > key.vns[1]) {
            uint32_t tmp = key.vns[0];
            key.vns[0] = key.vns[1];
            key.vns[1] = tmp;
        } else if (key.opcode == TTAC_OP_ICMP) {
            if (key.cmp_pred == TTAC_CMP_SGT) {
                uint32_t tmp = key.vns[0];
                key.vns[0] = key.vns[1];
                key.vns[1] = tmp;
                key.cmp_pred = TTAC_CMP_SLT;
            } else if (key.cmp_pred == TTAC_CMP_SGE) {
                uint32_t tmp = key.vns[0];
                key.vns[0] = key.vns[1];
                key.vns[1] = tmp;
                key.cmp_pred = TTAC_CMP_SLE;
            }
        }
    }
    return key;
}

static bool lvn_key_equal(const LvnExprKey *left, const LvnExprKey *right)
{
    if (left->opcode != right->opcode || left->operand_count != right->operand_count)
        return false;
    if (left->opcode == TTAC_OP_ICMP && left->cmp_pred != right->cmp_pred)
        return false;
    if (!ttac_type_equal(left->res_type, right->res_type))
        return false;
    if (left->op_type.kind != TTAC_TYPE_INVALID &&
        !ttac_type_equal(left->op_type, right->op_type))
        return false;
    if (left->src_type.kind != TTAC_TYPE_INVALID &&
        !ttac_type_equal(left->src_type, right->src_type))
        return false;
    if (left->operand_count >= 1 && left->vns[0] != right->vns[0]) return false;
    if (left->operand_count >= 2 && left->vns[1] != right->vns[1]) return false;
    return true;
}

/* ---------- 死代码消除安全边界判定 ---------- */
static bool is_dce_deletable(const TtacInst *inst)
{
    if (inst->result.kind != TTAC_OPERAND_TEMP) return false;
    switch (inst->opcode) {
    case TTAC_OP_COPY:
    case TTAC_OP_LOAD:
    case TTAC_OP_SEXT:
    case TTAC_OP_ZEXT:
    case TTAC_OP_TRUNC:
    case TTAC_OP_NEG:
    case TTAC_OP_NOT:
    case TTAC_OP_ADD:
    case TTAC_OP_SUB:
    case TTAC_OP_MUL:
    case TTAC_OP_AND:
    case TTAC_OP_OR:
    case TTAC_OP_XOR:
    case TTAC_OP_SHL:
    case TTAC_OP_ASHR:
    case TTAC_OP_LSHR:
    case TTAC_OP_ICMP:
    case TTAC_OP_TRUTH:
    case TTAC_OP_LNOT:
    case TTAC_OP_INDEXADDR:
    case TTAC_OP_ARRAYDECAY:
        return true;
    case TTAC_OP_SDIV:
    case TTAC_OP_SREM:
        return is_safe_div_divisor(inst->operands[1]);
    case TTAC_OP_CALL:
    case TTAC_OP_VOLATILE_LOAD16:
    default:
        return false;
    }
}

/* ---------- 单函数局部优化流水线 ---------- */
static bool optimize_function(TtacFunction *func, unsigned flags,
                              TtacOptStats *stats, bool *ir_mutated_out)
{
    size_t value_count = 0;
    size_t max_block_insts = 1;
    TtacOperand *repl = NULL;
    LocalMemFact *mem_facts = NULL;
    LvnOperandEntry *lvn_ops = NULL;
    LvnExprEntry *lvn_exprs = NULL;
    size_t *use_counts = NULL;
    TtacBlock *block;
    size_t mem_cap;
    size_t lvn_op_cap;
    size_t lvn_expr_cap;
    bool ir_mutated = false;

    if (ir_mutated_out != NULL) *ir_mutated_out = false;
    if (!assign_dense_value_ids(func, &value_count)) return false;
    for (block = func->blocks; block != NULL; block = block->next) {
        if (block->inst_count > max_block_insts) max_block_insts = block->inst_count;
    }

    mem_cap = func->local_count + max_block_insts + 1;
    lvn_op_cap = max_block_insts * 3 + 4;
    lvn_expr_cap = max_block_insts + 2;

    repl = calloc(value_count + 1, sizeof(*repl));
    mem_facts = calloc(mem_cap, sizeof(*mem_facts));
    lvn_ops = calloc(lvn_op_cap, sizeof(*lvn_ops));
    lvn_exprs = calloc(lvn_expr_cap, sizeof(*lvn_exprs));
    use_counts = calloc(value_count + 1, sizeof(*use_counts));
    if (repl == NULL || mem_facts == NULL || lvn_ops == NULL ||
        lvn_exprs == NULL || use_counts == NULL) {
        free(repl);
        free(mem_facts);
        free(lvn_ops);
        free(lvn_exprs);
        free(use_counts);
        return false;
    }

    /* Phase A：逐基本块执行替换解析、存储前向传播、常量/代数折叠、复制传播与 LVN CSE。 */
    for (block = func->blocks; block != NULL; block = block->next) {
        size_t mem_count = 0;
        size_t lvn_op_count = 0;
        size_t lvn_expr_count = 0;
        uint32_t next_vn = 1;
        TtacInst *inst;

        for (inst = block->first_inst; inst != NULL; inst = inst->next) {
            uint32_t k;
            uint32_t def_id = inst->result.kind == TTAC_OPERAND_TEMP
                ? inst->result.value_id : UINT32_MAX;

            /* 先把输入操作数统一解析到当前最新的代表元。 */
            for (k = 0; k < inst->operand_count; k++) {
                if (inst->operands[k].kind == TTAC_OPERAND_TEMP ||
                    inst->operands[k].kind == TTAC_OPERAND_PARAM) {
                    TtacOperand resolved = resolve_operand(inst->operands[k], repl, value_count);
                    if (!ttac_operand_equal(inst->operands[k], resolved)) {
                        inst->operands[k] = resolved;
                        ir_mutated = true;
                    }
                }
            }

            /* 终结指令上的常量条件分支化简（br 1:i1 / 0:i1 / 同目标 -> jmp）。 */
            if ((flags & TTAC_OPT_CONST_FOLD) != 0 && inst->opcode == TTAC_OP_BR) {
                if (inst->operands[0].kind == TTAC_OPERAND_CONST) {
                    uint32_t c = ttac_const_bits(ttac_type_i1(), inst->operands[0].const_value);
                    TtacOperand target = (c != 0) ? inst->operands[1] : inst->operands[2];
                    inst->opcode = TTAC_OP_JMP;
                    inst->operands[0] = target;
                    inst->operands[1] = ttac_operand_none();
                    inst->operands[2] = ttac_operand_none();
                    inst->operand_count = 1;
                    stats->const_folded++;
                    ir_mutated = true;
                    continue;
                }
                if (ttac_operand_equal(inst->operands[1], inst->operands[2])) {
                    TtacOperand target = inst->operands[1];
                    inst->opcode = TTAC_OP_JMP;
                    inst->operands[0] = target;
                    inst->operands[1] = ttac_operand_none();
                    inst->operands[2] = ttac_operand_none();
                    inst->operand_count = 1;
                    stats->algebraic_simplified++;
                    ir_mutated = true;
                    continue;
                }
            }

            /* 1. 局部标量内存前向传播（Store-to-Load Forwarding）与屏障失效 */
            if ((flags & TTAC_OPT_MEM_FORWARD) != 0) {
                if (inst->opcode == TTAC_OP_CALL ||
                    inst->opcode == TTAC_OP_VOLATILE_STORE16) {
                    mem_count = 0;
                } else if (inst->opcode == TTAC_OP_STORE &&
                           is_local_scalar_addr(inst->operands[1])) {
                    mem_fact_record(mem_facts, &mem_count, mem_cap,
                                    inst->operands[1].name, inst->op_type,
                                    inst->operands[0]);
                    continue;
                } else if (inst->opcode == TTAC_OP_LOAD &&
                           def_id != UINT32_MAX &&
                           is_local_scalar_addr(inst->operands[0])) {
                    TtacOperand known_val;
                    if (mem_fact_lookup(mem_facts, mem_count,
                                        inst->operands[0].name, inst->op_type,
                                        &known_val)) {
                        repl[def_id] = resolve_operand(known_val, repl, value_count);
                        stats->mem_forwarded++;
                        continue;
                    }
                    /* 同一局部标量的重复 load 在无介入屏障时也可直接复用首次 load 结果。 */
                    mem_fact_record(mem_facts, &mem_count, mem_cap,
                                    inst->operands[0].name, inst->op_type,
                                    inst->result);
                    continue;
                }
            }

            /* 2. 复制传播（Copy Propagation） */
            if ((flags & TTAC_OPT_COPY_PROP) != 0 &&
                inst->opcode == TTAC_OP_COPY && def_id != UINT32_MAX) {
                repl[def_id] = inst->operands[0];
                stats->copies_propagated++;
                continue;
            }

            /* 3. 常量折叠与安全代数/移位化简 */
            if ((flags & TTAC_OPT_CONST_FOLD) != 0 && def_id != UINT32_MAX) {
                TtacOperand folded;
                if (try_fold_constant_inst(inst, &folded)) {
                    repl[def_id] = folded;
                    stats->const_folded++;
                    continue;
                }
                {
                    TtacOperand simplified;
                    bool mutated = false;
                    if (try_simplify_algebraic(inst, &simplified, &mutated)) {
                        repl[def_id] = resolve_operand(simplified, repl, value_count);
                        stats->algebraic_simplified++;
                        continue;
                    }
                    if (mutated) {
                        stats->algebraic_simplified++;
                        ir_mutated = true;
                        /* 原地强度削弱后的新指令（例如 mul -> shl）仍可继续参与后续 CSE！ */
                    }
                }
            }

            /* 4. 基于带类型局部值编号（LVN）的公共子表达式消除 */
            if ((flags & TTAC_OPT_CSE) != 0 && is_cse_eligible(inst)) {
                LvnExprKey key = build_lvn_key(inst, lvn_ops, &lvn_op_count,
                                               lvn_op_cap, &next_vn);
                size_t e;
                bool hit = false;
                for (e = 0; e < lvn_expr_count; e++) {
                    if (lvn_key_equal(&lvn_exprs[e].key, &key)) {
                        repl[def_id] = resolve_operand(lvn_exprs[e].leader, repl, value_count);
                        stats->cse_eliminated++;
                        hit = true;
                        break;
                    }
                }
                if (!hit && lvn_expr_count < lvn_expr_cap) {
                    lvn_exprs[lvn_expr_count++] = (LvnExprEntry){key, inst->result};
                }
            }
        }
    }

    /* Phase B：迭代使用计数死代码消除（TTAC_OPT_DCE）。 */
    if ((flags & TTAC_OPT_DCE) != 0) {
        size_t total_insts = 0;
        TtacInst **all_insts = NULL;
        bool *dead = NULL;
        size_t idx = 0;
        bool changed = true;

        for (block = func->blocks; block != NULL; block = block->next) {
            total_insts += block->inst_count;
        }
        all_insts = calloc(total_insts + 1, sizeof(*all_insts));
        dead = calloc(total_insts + 1, sizeof(*dead));
        if (all_insts == NULL || dead == NULL) {
            free(all_insts);
            free(dead);
            free(repl);
            free(mem_facts);
            free(lvn_ops);
            free(lvn_exprs);
            free(use_counts);
            return false;
        }

        for (block = func->blocks; block != NULL; block = block->next) {
            TtacInst *inst;
            for (inst = block->first_inst; inst != NULL; inst = inst->next) {
                uint32_t k;
                all_insts[idx++] = inst;
                for (k = 0; k < inst->operand_count; k++) {
                    TtacOperand op = inst->operands[k];
                    if ((op.kind == TTAC_OPERAND_TEMP || op.kind == TTAC_OPERAND_PARAM) &&
                        op.value_id < value_count) {
                        use_counts[op.value_id]++;
                    }
                }
            }
        }

        while (changed) {
            size_t i;
            changed = false;
            for (i = 0; i < total_insts; i++) {
                TtacInst *inst = all_insts[i];
                if (dead[i]) continue;
                if (inst->result.kind == TTAC_OPERAND_TEMP &&
                    inst->result.value_id < value_count &&
                    use_counts[inst->result.value_id] == 0 &&
                    is_dce_deletable(inst)) {
                    uint32_t k;
                    dead[i] = true;
                    stats->dce_removed++;
                    ir_mutated = true;
                    changed = true;
                    for (k = 0; k < inst->operand_count; k++) {
                        TtacOperand op = inst->operands[k];
                        if ((op.kind == TTAC_OPERAND_TEMP || op.kind == TTAC_OPERAND_PARAM) &&
                            op.value_id < value_count &&
                            use_counts[op.value_id] > 0) {
                            use_counts[op.value_id]--;
                        }
                    }
                }
            }
        }

        /* 统一按原顺序重建各基本块指令链表（原地复用 arena 节点）。 */
        idx = 0;
        for (block = func->blocks; block != NULL; block = block->next) {
            size_t orig_count = block->inst_count;
            size_t j;
            ttac_block_clear_insts(block);
            for (j = 0; j < orig_count; j++, idx++) {
                if (!dead[idx]) ttac_block_link_inst(block, all_insts[idx]);
            }
        }

        free(all_insts);
        free(dead);
    }

    free(repl);
    free(mem_facts);
    free(lvn_ops);
    free(lvn_exprs);
    free(use_counts);
    if (ir_mutated_out != NULL) *ir_mutated_out = ir_mutated;
    return true;
}

bool ttac_optimize_module(TtacContext *context, unsigned flags, TtacOptStats *stats_out)
{
    enum { TTAC_OPT_MAX_ROUNDS = 6 };
    TtacOptStats local_stats;
    TtacValidationResult validation;
    TtacFunction *func;
    size_t max_rounds = ((flags & TTAC_OPT_DCE) != 0) ? TTAC_OPT_MAX_ROUNDS : 1u;
    size_t round;

    memset(&local_stats, 0, sizeof(local_stats));
    if (stats_out != NULL) *stats_out = local_stats;

    if (context == NULL || context->failed || context->module == NULL) return false;
    if (!ttac_module_validate(context, &validation)) return false;

    if (flags == TTAC_OPT_NONE) {
        if (stats_out != NULL) *stats_out = local_stats;
        return true;
    }

    for (round = 0; round < max_rounds; round++) {
        TtacOptStats round_stats;
        bool round_mutated = false;
        memset(&round_stats, 0, sizeof(round_stats));

        for (func = context->module->functions; func != NULL; func = func->next) {
            if (func->is_definition) {
                bool fn_mutated = false;
                if (!optimize_function(func, flags, &round_stats, &fn_mutated)) {
                    context->failed = true;
                    return false;
                }
                if (fn_mutated) round_mutated = true;
            }
        }

        local_stats.rounds++;
        local_stats.mem_forwarded        += round_stats.mem_forwarded;
        local_stats.const_folded         += round_stats.const_folded;
        local_stats.copies_propagated    += round_stats.copies_propagated;
        local_stats.cse_eliminated       += round_stats.cse_eliminated;
        local_stats.dce_removed          += round_stats.dce_removed;
        local_stats.algebraic_simplified += round_stats.algebraic_simplified;

        if (!round_mutated) break;
    }

    if (context->validation_mode == TTAC_VALIDATE_MINIC_CANONICAL) {
        context->validation_mode = TTAC_VALIDATE_MINIC_OPTIMIZED;
    }
    if (!ttac_module_validate(context, &validation)) return false;

    if (stats_out != NULL) *stats_out = local_stats;
    return true;
}
