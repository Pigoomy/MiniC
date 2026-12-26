/**
 * MiniC TTAC 静态语义与合法性验证器实现（TTAC v0.27 第 14 章）
 *
 * 逐项验证模块级符号表、全局初始化模式、特殊函数签名与调用策略、
 * 局部对象声明、控制流图终结与目标标签、支配树上的临时值先定义后使用、
 * 全指令集类型约束、连续 param/call 调用组以及 volatile 16 位访问对齐规则。
 */
#include "ttac_validate.h"
#include <stdlib.h>
#include <string.h>

const char *ttac_validation_code_text(TtacValidationCode code)
{
    switch (code) {
    case TTAC_VALID_OK: return "OK";
    case TTAC_INVALID_STRUCTURE: return "TTAC-STRUCTURE";
    case TTAC_TV_NAME_01: return "TV-NAME-01";
    case TTAC_TV_NAME_02: return "TV-NAME-02";
    case TTAC_TV_NAME_03: return "TV-NAME-03";
    case TTAC_TV_NAME_04: return "TV-NAME-04";
    case TTAC_TV_TYPE_01: return "TV-TYPE-01";
    case TTAC_TV_TYPE_02: return "TV-TYPE-02";
    case TTAC_TV_TYPE_03: return "TV-TYPE-03";
    case TTAC_TV_TYPE_04: return "TV-TYPE-04";
    case TTAC_TV_ADDR_01: return "TV-ADDR-01";
    case TTAC_TV_ADDR_02: return "TV-ADDR-02";
    case TTAC_TV_CFG_01: return "TV-CFG-01";
    case TTAC_TV_CFG_02: return "TV-CFG-02";
    case TTAC_TV_CFG_03: return "TV-CFG-03";
    case TTAC_TV_CALL_01: return "TV-CALL-01";
    case TTAC_TV_CALL_02: return "TV-CALL-02";
    case TTAC_TV_CALL_03: return "TV-CALL-03";
    case TTAC_TV_CALL_04: return "TV-CALL-04";
    case TTAC_TV_INIT_01: return "TV-INIT-01";
    case TTAC_TV_INIT_02: return "TV-INIT-02";
    case TTAC_TV_INIT_03: return "TV-INIT-03";
    case TTAC_TV_INIT_04: return "TV-INIT-04";
    case TTAC_TV_NORM_01: return "TV-NORM-01";
    case TTAC_TV_NORM_02: return "TV-NORM-02";
    case TTAC_TV_NORM_03: return "TV-NORM-03";
    case TTAC_TV_NORM_04: return "TV-NORM-04";
    case TTAC_TV_EFFECT_01: return "TV-EFFECT-01";
    case TTAC_TV_EFFECT_02: return "TV-EFFECT-02";
    case TTAC_TV_EFFECT_03: return "TV-EFFECT-03";
    }
    return "TTAC-UNKNOWN";
}

static bool fail_validation(TtacValidationResult *result, TtacValidationCode code,
                            const char *message, const char *function_name,
                            const char *block_label, const char *subject_name)
{
    if (result != NULL) {
        result->code = code;
        result->rule = ttac_validation_code_text(code);
        result->message = message;
        result->function_name = function_name;
        result->block_label = block_label;
        result->subject_name = subject_name;
    }
    return false;
}

static bool is_interrupt_name(const char *name)
{
    return name != NULL &&
           (strcmp(name, "interruptServer0") == 0 ||
            strcmp(name, "interruptServer1") == 0);
}

static bool is_valid_return_type(TtacType type)
{
    return type.kind == TTAC_TYPE_VOID || ttac_type_is_integer(type);
}

static bool is_valid_param_type(TtacType type)
{
    if (ttac_type_is_integer(type)) return true;
    if (type.kind == TTAC_TYPE_ADDR) return ttac_type_is_object(ttac_type_pointee(type));
    return false;
}

static bool signatures_compatible(const TtacFunction *left, const TtacFunction *right)
{
    const TtacParam *lp;
    const TtacParam *rp;
    if (!ttac_type_equal(left->return_type, right->return_type)) return false;
    if (left->param_count != right->param_count) return false;
    lp = left->params;
    rp = right->params;
    while (lp != NULL && rp != NULL) {
        if (!ttac_type_equal(lp->type, rp->type)) return false;
        lp = lp->next;
        rp = rp->next;
    }
    return lp == NULL && rp == NULL;
}

/* ---------- 模块级查找表 ---------- */
typedef struct ModuleSymbolEntry {
    const char *name;
    const TtacGlobal *global;
    const TtacFunction *function;
    bool has_definition;
} ModuleSymbolEntry;

typedef struct FunctionValueDef {
    const char *name;
    TtacType type;
    bool is_param;
    size_t def_block;
    size_t def_inst;
    size_t use_count;
} FunctionValueDef;

static const ModuleSymbolEntry *find_module_symbol(const ModuleSymbolEntry *entries,
                                                   size_t count, const char *name)
{
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) == 0) return &entries[i];
    }
    return NULL;
}

static ModuleSymbolEntry *find_module_symbol_mut(ModuleSymbolEntry *entries,
                                                 size_t count, const char *name)
{
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) == 0) return &entries[i];
    }
    return NULL;
}

static const TtacLocal *find_local(const TtacFunction *function, const char *name)
{
    const TtacLocal *local;
    if (name == NULL) return NULL;
    for (local = function->locals; local != NULL; local = local->next) {
        if (local->name != NULL && strcmp(local->name, name) == 0) return local;
    }
    return NULL;
}

static bool find_block_index(const TtacBlock *const *blocks, size_t block_count,
                             const char *label, size_t *index_out)
{
    size_t i;
    if (label == NULL) return false;
    for (i = 0; i < block_count; i++) {
        if (strcmp(blocks[i]->label, label) == 0) {
            if (index_out != NULL) *index_out = i;
            return true;
        }
    }
    return false;
}

static FunctionValueDef *find_value_def(FunctionValueDef *defs, size_t count, const char *name)
{
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0; i < count; i++) {
        if (strcmp(defs[i].name, name) == 0) return &defs[i];
    }
    return NULL;
}

/* ---------- CFG 可达性与支配集合 ---------- */
typedef struct CfgDomInfo {
    size_t block_count;
    size_t words_per_set;
    bool *reachable;
    uint64_t *dom_bits;
    size_t (*succ)[2];
    size_t *succ_count;
} CfgDomInfo;

static void cfg_dom_destroy(CfgDomInfo *cfg)
{
    if (cfg == NULL) return;
    free(cfg->reachable);
    free(cfg->dom_bits);
    free(cfg->succ);
    free(cfg->succ_count);
    memset(cfg, 0, sizeof(*cfg));
}

static bool dom_test(const CfgDomInfo *cfg, size_t block, size_t dominator)
{
    const uint64_t *set = cfg->dom_bits + block * cfg->words_per_set;
    return (set[dominator / 64] & (UINT64_C(1) << (dominator % 64))) != 0;
}

static bool cfg_dom_build(CfgDomInfo *cfg, const TtacBlock *const *blocks, size_t block_count)
{
    size_t *queue = NULL;
    uint64_t *scratch = NULL;
    size_t head = 0;
    size_t tail = 0;
    size_t i;
    size_t w;
    bool changed;

    memset(cfg, 0, sizeof(*cfg));
    cfg->block_count = block_count;
    cfg->words_per_set = (block_count + 63) / 64;
    if (cfg->words_per_set == 0) cfg->words_per_set = 1;

    cfg->reachable = calloc(block_count, sizeof(*cfg->reachable));
    cfg->dom_bits = calloc(block_count * cfg->words_per_set, sizeof(*cfg->dom_bits));
    cfg->succ = calloc(block_count, sizeof(*cfg->succ));
    cfg->succ_count = calloc(block_count, sizeof(*cfg->succ_count));
    queue = calloc(block_count, sizeof(*queue));
    scratch = calloc(cfg->words_per_set, sizeof(*scratch));
    if (cfg->reachable == NULL || cfg->dom_bits == NULL || cfg->succ == NULL ||
        cfg->succ_count == NULL || queue == NULL || scratch == NULL) {
        free(queue);
        free(scratch);
        cfg_dom_destroy(cfg);
        return false;
    }

    for (i = 0; i < block_count; i++) {
        const TtacInst *term = blocks[i]->last_inst;
        if (term->opcode == TTAC_OP_JMP) {
            size_t target = 0;
            if (find_block_index(blocks, block_count, term->operands[0].name, &target)) {
                cfg->succ[i][0] = target;
                cfg->succ_count[i] = 1;
            }
        } else if (term->opcode == TTAC_OP_BR) {
            size_t t_idx = 0;
            size_t f_idx = 0;
            if (find_block_index(blocks, block_count, term->operands[1].name, &t_idx) &&
                find_block_index(blocks, block_count, term->operands[2].name, &f_idx)) {
                cfg->succ[i][0] = t_idx;
                cfg->succ_count[i] = 1;
                if (f_idx != t_idx) {
                    cfg->succ[i][1] = f_idx;
                    cfg->succ_count[i] = 2;
                }
            }
        }
    }

    cfg->reachable[0] = true;
    queue[tail++] = 0;
    while (head < tail) {
        size_t cur = queue[head++];
        for (i = 0; i < cfg->succ_count[cur]; i++) {
            size_t nxt = cfg->succ[cur][i];
            if (!cfg->reachable[nxt]) {
                cfg->reachable[nxt] = true;
                queue[tail++] = nxt;
            }
        }
    }

    /* 初始化支配集：entry 只受自身支配，其余可达块初始化为全集。 */
    cfg->dom_bits[0] = UINT64_C(1);
    for (i = 1; i < block_count; i++) {
        uint64_t *row = cfg->dom_bits + i * cfg->words_per_set;
        if (!cfg->reachable[i]) continue;
        for (w = 0; w < cfg->words_per_set; w++) row[w] = UINT64_MAX;
        if (block_count % 64 != 0) {
            row[cfg->words_per_set - 1] = (UINT64_C(1) << (block_count % 64)) - 1u;
        }
    }

    changed = true;
    while (changed) {
        changed = false;
        for (i = 1; i < block_count; i++) {
            uint64_t *row;
            bool first_pred = true;
            size_t p;
            if (!cfg->reachable[i]) continue;
            for (p = 0; p < block_count; p++) {
                size_t s;
                bool is_pred = false;
                if (!cfg->reachable[p]) continue;
                for (s = 0; s < cfg->succ_count[p]; s++) {
                    if (cfg->succ[p][s] == i) {
                        is_pred = true;
                        break;
                    }
                }
                if (!is_pred) continue;
                if (first_pred) {
                    memcpy(scratch, cfg->dom_bits + p * cfg->words_per_set,
                           cfg->words_per_set * sizeof(*scratch));
                    first_pred = false;
                } else {
                    for (w = 0; w < cfg->words_per_set; w++) {
                        scratch[w] &= cfg->dom_bits[p * cfg->words_per_set + w];
                    }
                }
            }
            if (first_pred) continue;
            scratch[i / 64] |= (UINT64_C(1) << (i % 64));
            row = cfg->dom_bits + i * cfg->words_per_set;
            for (w = 0; w < cfg->words_per_set; w++) {
                if (row[w] != scratch[w]) {
                    row[w] = scratch[w];
                    changed = true;
                }
            }
        }
    }

    free(queue);
    free(scratch);
    return true;
}

/* ---------- 操作数合法性检查 ---------- */
static bool check_value_operand(TtacOperand operand, size_t block_idx, size_t inst_idx,
                                FunctionValueDef *defs, size_t def_count,
                                const CfgDomInfo *cfg, const TtacFunction *func,
                                const TtacBlock *block, TtacValidationResult *result)
{
    if (!ttac_type_is_value(operand.type)) {
        return fail_validation(result, TTAC_TV_TYPE_02,
                               "value operand does not carry a valid value type",
                               func->name, block->label, operand.name);
    }
    if (operand.kind == TTAC_OPERAND_CONST) {
        if (!ttac_type_is_scalar(operand.type) ||
            !ttac_const_in_range(operand.type, operand.const_value)) {
            return fail_validation(result, TTAC_TV_TYPE_04,
                                   "typed integer constant is outside the permitted width range",
                                   func->name, block->label, NULL);
        }
        return true;
    }
    if (operand.kind == TTAC_OPERAND_TEMP || operand.kind == TTAC_OPERAND_PARAM) {
        FunctionValueDef *def;
        if (!ttac_is_valid_bare_name(operand.name)) {
            return fail_validation(result, TTAC_INVALID_STRUCTURE,
                                   "malformed value operand name",
                                   func->name, block->label, operand.name);
        }
        def = find_value_def(defs, def_count, operand.name);
        if (def == NULL) {
            return fail_validation(result, TTAC_TV_NAME_01,
                                   "virtual value is used without a definition in this function",
                                   func->name, block->label, operand.name);
        }
        if ((operand.kind == TTAC_OPERAND_PARAM) != def->is_param ||
            !ttac_type_equal(operand.type, def->type)) {
            return fail_validation(result, TTAC_TV_NAME_01,
                                   "use type or value category does not match its definition",
                                   func->name, block->label, operand.name);
        }
        if (!def->is_param) {
            if (def->def_block == block_idx) {
                if (def->def_inst >= inst_idx) {
                    return fail_validation(result, TTAC_TV_NAME_01,
                                           "virtual temporary is used before its definition in the block",
                                           func->name, block->label, operand.name);
                }
            } else if (cfg->reachable[block_idx] &&
                       (!cfg->reachable[def->def_block] ||
                        !dom_test(cfg, block_idx, def->def_block))) {
                return fail_validation(result, TTAC_TV_NAME_01,
                                       "defining block does not dominate temporary value use",
                                       func->name, block->label, operand.name);
            }
        }
        def->use_count++;
        return true;
    }
    return fail_validation(result, TTAC_TV_TYPE_02,
                           "expected a value operand (temporary, parameter or typed constant)",
                           func->name, block->label, operand.name);
}

static bool check_address_operand(TtacOperand operand, size_t block_idx, size_t inst_idx,
                                  const ModuleSymbolEntry *mod_syms, size_t mod_sym_count,
                                  FunctionValueDef *defs, size_t def_count,
                                  const CfgDomInfo *cfg, const TtacFunction *func,
                                  const TtacBlock *block, TtacValidationResult *result)
{
    TtacType pointee;
    if (operand.type.kind != TTAC_TYPE_ADDR) {
        return fail_validation(result, TTAC_TV_TYPE_01,
                               "address operand must have addr<T> type",
                               func->name, block->label, operand.name);
    }
    pointee = ttac_type_pointee(operand.type);
    if (!ttac_type_is_object(pointee)) {
        return fail_validation(result, TTAC_TV_TYPE_01,
                               "addr<T> pointee is not a valid object type",
                               func->name, block->label, operand.name);
    }

    if (operand.kind == TTAC_OPERAND_LOCAL_ADDR) {
        const TtacLocal *local;
        if (!ttac_is_valid_bare_name(operand.name)) {
            return fail_validation(result, TTAC_INVALID_STRUCTURE,
                                   "malformed local address name",
                                   func->name, block->label, operand.name);
        }
        local = find_local(func, operand.name);
        if (local == NULL || !ttac_type_equal(local->type, pointee)) {
            return fail_validation(result, TTAC_TV_NAME_04,
                                   "local address &name is undeclared or disagrees with local declaration type",
                                   func->name, block->label, operand.name);
        }
        return true;
    }
    if (operand.kind == TTAC_OPERAND_GLOBAL_ADDR) {
        const ModuleSymbolEntry *sym;
        if (!ttac_is_valid_bare_name(operand.name)) {
            return fail_validation(result, TTAC_INVALID_STRUCTURE,
                                   "malformed global address name",
                                   func->name, block->label, operand.name);
        }
        sym = find_module_symbol(mod_syms, mod_sym_count, operand.name);
        if (sym == NULL || sym->global == NULL) {
            return fail_validation(result, sym != NULL && sym->function != NULL
                                       ? TTAC_TV_NAME_03 : TTAC_TV_TYPE_01,
                                   "global address @name does not refer to a declared global object",
                                   func->name, block->label, operand.name);
        }
        if (!ttac_type_equal(sym->global->type, pointee)) {
            return fail_validation(result, TTAC_TV_TYPE_01,
                                   "global address type disagrees with global object declaration",
                                   func->name, block->label, operand.name);
        }
        return true;
    }
    if (operand.kind == TTAC_OPERAND_TEMP || operand.kind == TTAC_OPERAND_PARAM) {
        return check_value_operand(operand, block_idx, inst_idx, defs, def_count,
                                   cfg, func, block, result);
    }
    return fail_validation(result, TTAC_TV_TYPE_01,
                           "invalid operand kind in address position",
                           func->name, block->label, operand.name);
}

static bool is_valid_conversion(TtacOpcode opcode, TtacType src, TtacType dst)
{
    if (opcode == TTAC_OP_SEXT) {
        return dst.kind == TTAC_TYPE_I32 &&
               (src.kind == TTAC_TYPE_I8 || src.kind == TTAC_TYPE_I16);
    }
    if (opcode == TTAC_OP_ZEXT) {
        return dst.kind == TTAC_TYPE_I32 &&
               (src.kind == TTAC_TYPE_I1 || src.kind == TTAC_TYPE_I8 || src.kind == TTAC_TYPE_I16);
    }
    if (opcode == TTAC_OP_TRUNC) {
        return src.kind == TTAC_TYPE_I32 &&
               (dst.kind == TTAC_TYPE_I8 || dst.kind == TTAC_TYPE_I16);
    }
    return false;
}

/* ---------- 单函数完整合法性检查 ---------- */
static bool validate_function_def(const TtacFunction *func, TtacValidationMode mode,
                                  const ModuleSymbolEntry *mod_syms, size_t mod_sym_count,
                                  TtacValidationResult *result)
{
    const TtacLocal *local;
    const TtacParam *param;
    const TtacBlock *block;
    const TtacBlock **blocks = NULL;
    FunctionValueDef *defs = NULL;
    const TtacInst **pending_params = NULL;
    size_t pending_cap = 0;
    size_t pending_count = 0;
    size_t block_count = 0;
    size_t total_insts = 0;
    size_t def_count = 0;
    size_t b_idx;
    CfgDomInfo cfg;
    bool cfg_ready = false;
    bool ok = false;

    memset(&cfg, 0, sizeof(cfg));

    /* 1. 检查局部对象声明（TV-NAME-04, TV-INIT-04） */
    for (local = func->locals; local != NULL; local = local->next) {
        const TtacLocal *prev;
        if (!ttac_is_valid_bare_name(local->name)) {
            return fail_validation(result, TTAC_TV_NAME_04,
                                   "invalid local object name",
                                   func->name, NULL, local->name);
        }
        if (!ttac_type_is_object(local->type)) {
            return fail_validation(result, TTAC_TV_NAME_04,
                                   "local declaration requires a valid integer or array object type",
                                   func->name, NULL, local->name);
        }
        for (prev = func->locals; prev != local; prev = prev->next) {
            if (strcmp(prev->name, local->name) == 0) {
                return fail_validation(result, TTAC_TV_NAME_04,
                                       "duplicate local object declaration in function",
                                       func->name, NULL, local->name);
            }
        }
    }

    /* 2. 检查基本块列表与唯一标签、终结指令（TV-CFG-01, TV-CFG-02） */
    if (func->blocks == NULL) {
        return fail_validation(result, TTAC_TV_CFG_02,
                               "function definition must contain at least one basic block",
                               func->name, NULL, func->name);
    }
    for (block = func->blocks; block != NULL; block = block->next) {
        const TtacInst *inst;
        if (!ttac_is_valid_bare_name(block->label)) {
            return fail_validation(result, TTAC_TV_CFG_01,
                                   "invalid basic block label name",
                                   func->name, block->label, block->label);
        }
        block_count++;
        for (inst = block->first_inst; inst != NULL; inst = inst->next) total_insts++;
    }

    blocks = calloc(block_count, sizeof(*blocks));
    defs = calloc(func->param_count + total_insts + 1, sizeof(*defs));
    if (blocks == NULL || defs == NULL) {
        free(blocks);
        free(defs);
        return fail_validation(result, TTAC_INVALID_STRUCTURE,
                               "out of memory while building validation index",
                               func->name, NULL, NULL);
    }

    b_idx = 0;
    for (block = func->blocks; block != NULL; block = block->next) {
        size_t prev_b;
        for (prev_b = 0; prev_b < b_idx; prev_b++) {
            if (strcmp(blocks[prev_b]->label, block->label) == 0) {
                fail_validation(result, TTAC_TV_CFG_01,
                                "duplicate basic block label in function",
                                func->name, block->label, block->label);
                goto cleanup;
            }
        }
        blocks[b_idx++] = block;
    }

    /* 3. 建立 % 值命名空间（形参值 + 单次定义的虚拟临时值，TV-NAME-02） */
    for (param = func->params; param != NULL; param = param->next) {
        if (!ttac_is_valid_bare_name(param->name)) {
            fail_validation(result, TTAC_INVALID_STRUCTURE,
                            "malformed parameter value name",
                            func->name, NULL, param->name);
            goto cleanup;
        }
        if (find_value_def(defs, def_count, param->name) != NULL) {
            fail_validation(result, TTAC_TV_NAME_02,
                            "duplicate parameter value name in function",
                            func->name, NULL, param->name);
            goto cleanup;
        }
        defs[def_count++] = (FunctionValueDef){param->name, param->type, true, 0, 0, 0};
    }

    for (b_idx = 0; b_idx < block_count; b_idx++) {
        const TtacBlock *cur_block = blocks[b_idx];
        const TtacInst *inst;
        size_t i_idx = 0;
        if (cur_block->first_inst == NULL || cur_block->last_inst == NULL) {
            fail_validation(result, TTAC_TV_CFG_02,
                            "basic block is empty and lacks a terminator",
                            func->name, cur_block->label, cur_block->label);
            goto cleanup;
        }
        for (inst = cur_block->first_inst; inst != NULL; inst = inst->next, i_idx++) {
            bool is_last = (inst == cur_block->last_inst && inst->next == NULL);
            if (!is_last && ttac_opcode_is_terminator(inst->opcode)) {
                fail_validation(result, TTAC_TV_CFG_02,
                                "ordinary instruction appears after a terminator in basic block",
                                func->name, cur_block->label, cur_block->label);
                goto cleanup;
            }
            if (is_last && !ttac_opcode_is_terminator(inst->opcode)) {
                fail_validation(result, TTAC_TV_CFG_02,
                                "basic block does not end with a terminator instruction",
                                func->name, cur_block->label, cur_block->label);
                goto cleanup;
            }
            if (inst->result.kind != TTAC_OPERAND_NONE) {
                if (inst->result.kind != TTAC_OPERAND_TEMP ||
                    !ttac_is_valid_bare_name(inst->result.name)) {
                    fail_validation(result, TTAC_INVALID_STRUCTURE,
                                    "instruction destination must be a valid %temporary",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!ttac_type_is_value(inst->result.type)) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "instruction destination does not have a valid value type",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (find_value_def(defs, def_count, inst->result.name) != NULL) {
                    fail_validation(result, TTAC_TV_NAME_02,
                                    "virtual value is defined more than once in the same function",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                defs[def_count++] = (FunctionValueDef){
                    inst->result.name, inst->result.type, false, b_idx, i_idx, 0
                };
            }
        }
    }

    /* 4. 先校验所有控制转移目标标签存在（TV-CFG-01），再构造 CFG 支配关系 */
    for (b_idx = 0; b_idx < block_count; b_idx++) {
        const TtacBlock *cur_block = blocks[b_idx];
        const TtacInst *term = cur_block->last_inst;
        if (term->opcode == TTAC_OP_JMP) {
            if (term->result.kind != TTAC_OPERAND_NONE || term->operand_count != 1 ||
                term->operands[0].kind != TTAC_OPERAND_LABEL ||
                !find_block_index(blocks, block_count, term->operands[0].name, NULL)) {
                fail_validation(result, TTAC_TV_CFG_01,
                                "jmp target label does not exist in current function",
                                func->name, cur_block->label, term->operands[0].name);
                goto cleanup;
            }
        } else if (term->opcode == TTAC_OP_BR) {
            if (term->result.kind != TTAC_OPERAND_NONE || term->operand_count != 3 ||
                term->operands[1].kind != TTAC_OPERAND_LABEL ||
                term->operands[2].kind != TTAC_OPERAND_LABEL ||
                !find_block_index(blocks, block_count, term->operands[1].name, NULL) ||
                !find_block_index(blocks, block_count, term->operands[2].name, NULL)) {
                fail_validation(result, TTAC_TV_CFG_01,
                                "br target labels must exist in current function",
                                func->name, cur_block->label, cur_block->label);
                goto cleanup;
            }
        }
    }

    if (!cfg_dom_build(&cfg, blocks, block_count)) {
        fail_validation(result, TTAC_INVALID_STRUCTURE,
                        "out of memory while computing CFG dominators",
                        func->name, NULL, NULL);
        goto cleanup;
    }
    cfg_ready = true;

    /* 5. 逐基本块、逐指令检查类型、调用组与副作用规则 */
    for (b_idx = 0; b_idx < block_count; b_idx++) {
        const TtacBlock *cur_block = blocks[b_idx];
        const TtacInst *inst;
        size_t i_idx = 0;
        pending_count = 0;

        for (inst = cur_block->first_inst; inst != NULL; inst = inst->next, i_idx++) {
            if (pending_count > 0 && inst->opcode != TTAC_OP_PARAM &&
                inst->opcode != TTAC_OP_CALL) {
                fail_validation(result, TTAC_TV_CALL_02,
                                "param sequence must immediately precede its matching call",
                                func->name, cur_block->label, ttac_opcode_name(inst->opcode));
                goto cleanup;
            }

            switch (inst->opcode) {
            case TTAC_OP_COPY:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    !ttac_type_is_value(inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "copy requires one value operand and a valid value type",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (!ttac_type_equal(inst->result.type, inst->op_type) ||
                    !ttac_type_equal(inst->operands[0].type, inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_01,
                                    "copy result, suffix and source operand types must match",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_LOAD:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    !ttac_type_is_integer(inst->op_type) ||
                    !ttac_type_equal(inst->result.type, inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_01,
                                    "load requires i8/i16/i32 result matching load suffix",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_address_operand(inst->operands[0], b_idx, i_idx, mod_syms, mod_sym_count,
                                           defs, def_count, &cfg, func, cur_block, result))
                    goto cleanup;
                if (!ttac_type_equal(ttac_type_pointee(inst->operands[0].type), inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_01,
                                    "load value type must match address pointee type",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_STORE:
                if (inst->result.kind != TTAC_OPERAND_NONE || inst->operand_count != 2 ||
                    !ttac_type_is_integer(inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_01,
                                    "store requires no result and an i8/i16/i32 suffix",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result) ||
                    !check_address_operand(inst->operands[1], b_idx, i_idx, mod_syms, mod_sym_count,
                                           defs, def_count, &cfg, func, cur_block, result))
                    goto cleanup;
                if (!ttac_type_equal(inst->operands[0].type, inst->op_type) ||
                    !ttac_type_equal(ttac_type_pointee(inst->operands[1].type), inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_01,
                                    "store value type and address pointee type must match suffix",
                                    func->name, cur_block->label, inst->operands[1].name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_SEXT:
            case TTAC_OP_ZEXT:
            case TTAC_OP_TRUNC:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    !is_valid_conversion(inst->opcode, inst->src_type, inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_03,
                                    "invalid sext/zext/trunc source-target type pair",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (mode == TTAC_VALIDATE_MINIC_CANONICAL && inst->opcode == TTAC_OP_ZEXT &&
                    (inst->src_type.kind == TTAC_TYPE_I8 || inst->src_type.kind == TTAC_TYPE_I16)) {
                    fail_validation(result, TTAC_TV_NORM_03,
                                    "MiniC canonical promotion of signed char/short must use sext, not zext",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (!ttac_type_equal(inst->operands[0].type, inst->src_type) ||
                    !ttac_type_equal(inst->result.type, inst->op_type)) {
                    fail_validation(result, TTAC_TV_TYPE_03,
                                    "conversion operand or result type disagrees with conversion suffix",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_NEG:
            case TTAC_OP_NOT:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    inst->op_type.kind != TTAC_TYPE_I32 ||
                    inst->result.type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "unary arithmetic/bitwise operation requires i32",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "unary arithmetic/bitwise input must be i32",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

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
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 2 ||
                    inst->op_type.kind != TTAC_TYPE_I32 ||
                    inst->result.type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "binary arithmetic/bitwise/shift operation requires i32",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result) ||
                    !check_value_operand(inst->operands[1], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I32 ||
                    inst->operands[1].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "binary arithmetic/bitwise/shift operands must both be i32",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_ICMP:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 2 ||
                    ttac_cmp_pred_name(inst->cmp_pred) == NULL ||
                    inst->op_type.kind != TTAC_TYPE_I32 ||
                    inst->result.type.kind != TTAC_TYPE_I1) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "icmp requires i32 suffix, valid predicate and i1 result",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result) ||
                    !check_value_operand(inst->operands[1], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I32 ||
                    inst->operands[1].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "icmp operands must both be i32",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_TRUTH:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    inst->op_type.kind != TTAC_TYPE_I32 ||
                    inst->result.type.kind != TTAC_TYPE_I1) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "truth.i32 requires i32 input and i1 result",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "truth.i32 operand must be i32",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_LNOT:
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    inst->op_type.kind != TTAC_TYPE_I1 ||
                    inst->result.type.kind != TTAC_TYPE_I1) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "lnot.i1 requires i1 input and i1 result",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I1) {
                    fail_validation(result, TTAC_TV_TYPE_02,
                                    "lnot.i1 operand must be i1",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_INDEXADDR: {
                TtacType expected_res;
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 2 ||
                    !ttac_type_is_integer(inst->op_type)) {
                    fail_validation(result, TTAC_TV_ADDR_01,
                                    "indexaddr requires integer element suffix and result",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                expected_res = ttac_type_addr(inst->op_type);
                if (!ttac_type_equal(inst->result.type, expected_res)) {
                    fail_validation(result, TTAC_TV_ADDR_01,
                                    "indexaddr.T result must have type addr<T>",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_address_operand(inst->operands[0], b_idx, i_idx, mod_syms, mod_sym_count,
                                           defs, def_count, &cfg, func, cur_block, result) ||
                    !check_value_operand(inst->operands[1], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_ADDR ||
                    inst->operands[0].type.element != inst->op_type.kind ||
                    inst->operands[1].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_ADDR_01,
                                    "indexaddr.T requires addr<array[N] of T> or addr<T> base and i32 index",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;
            }

            case TTAC_OP_ARRAYDECAY: {
                TtacType expected_res;
                if (inst->result.kind != TTAC_OPERAND_TEMP || inst->operand_count != 1 ||
                    !ttac_type_is_integer(inst->op_type)) {
                    fail_validation(result, TTAC_TV_ADDR_02,
                                    "arraydecay requires integer element suffix and result",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                expected_res = ttac_type_addr(inst->op_type);
                if (!ttac_type_equal(inst->result.type, expected_res)) {
                    fail_validation(result, TTAC_TV_ADDR_02,
                                    "arraydecay.T result must have type addr<T>",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_address_operand(inst->operands[0], b_idx, i_idx, mod_syms, mod_sym_count,
                                           defs, def_count, &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_ADDR ||
                    !inst->operands[0].type.target_is_array ||
                    inst->operands[0].type.element != inst->op_type.kind) {
                    fail_validation(result, TTAC_TV_ADDR_02,
                                    "arraydecay.T source must be addr<array[N] of T> (cannot decay addr<T>)",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                break;
            }

            case TTAC_OP_PARAM:
                if (inst->result.kind != TTAC_OPERAND_NONE || inst->operand_count != 1) {
                    fail_validation(result, TTAC_TV_CALL_02,
                                    "param instruction cannot produce a result and takes 1 operand",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (inst->index_or_argc != pending_count + 1) {
                    fail_validation(result, TTAC_TV_CALL_02,
                                    "param indices must form a contiguous 1..N sequence",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (!is_valid_param_type(inst->op_type)) {
                    fail_validation(result, TTAC_TV_CALL_03,
                                    "param type must be i8/i16/i32 or addr<object>",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (!ttac_type_equal(inst->operands[0].type, inst->op_type)) {
                    fail_validation(result, TTAC_TV_CALL_03,
                                    "param operand type disagrees with param type annotation",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                if (pending_count == pending_cap) {
                    size_t next_cap = pending_cap == 0 ? 16 : pending_cap * 2;
                    const TtacInst **grown = realloc(pending_params, next_cap * sizeof(*grown));
                    if (grown == NULL) {
                        fail_validation(result, TTAC_INVALID_STRUCTURE,
                                        "out of memory while validating call arguments",
                                        func->name, cur_block->label, NULL);
                        goto cleanup;
                    }
                    pending_params = grown;
                    pending_cap = next_cap;
                }
                pending_params[pending_count++] = inst;
                break;

            case TTAC_OP_CALL: {
                const ModuleSymbolEntry *callee_sym;
                const TtacFunction *callee;
                const TtacParam *formal;
                size_t arg_idx;

                if (inst->operand_count != 1 || inst->operands[0].kind != TTAC_OPERAND_FUNC_SYM ||
                    !ttac_is_valid_bare_name(inst->operands[0].name)) {
                    fail_validation(result, TTAC_TV_CALL_01,
                                    "call target must be a valid @function symbol",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                if (inst->index_or_argc != pending_count) {
                    fail_validation(result, TTAC_TV_CALL_02,
                                    "call argc does not match preceding contiguous param sequence",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                if (!is_valid_return_type(inst->op_type)) {
                    fail_validation(result, TTAC_TV_CALL_03,
                                    "call return suffix must be void or i8/i16/i32",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                callee_sym = find_module_symbol(mod_syms, mod_sym_count, inst->operands[0].name);
                if (callee_sym == NULL || callee_sym->function == NULL) {
                    fail_validation(result, callee_sym != NULL && callee_sym->global != NULL
                                        ? TTAC_TV_NAME_03 : TTAC_TV_CALL_01,
                                    "call target @name is not a declared function in this module",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                callee = callee_sym->function;
                if (is_interrupt_name(callee->name) || is_interrupt_name(func->name)) {
                    fail_validation(result, TTAC_TV_CALL_04,
                                    "interrupt handlers cannot be called or call ordinary functions",
                                    func->name, cur_block->label, callee->name);
                    goto cleanup;
                }
                if (!ttac_type_equal(inst->op_type, callee->return_type)) {
                    fail_validation(result, TTAC_TV_CALL_01,
                                    "call return type suffix disagrees with function signature",
                                    func->name, cur_block->label, callee->name);
                    goto cleanup;
                }
                if (callee->return_type.kind == TTAC_TYPE_VOID) {
                    if (inst->result.kind != TTAC_OPERAND_NONE) {
                        fail_validation(result, TTAC_TV_CALL_01,
                                        "call.void must not define a result temporary",
                                        func->name, cur_block->label, callee->name);
                        goto cleanup;
                    }
                } else {
                    if (inst->result.kind != TTAC_OPERAND_TEMP ||
                        !ttac_type_equal(inst->result.type, callee->return_type)) {
                        fail_validation(result, TTAC_TV_CALL_01,
                                        "non-void call must define a result temporary matching return type",
                                        func->name, cur_block->label, callee->name);
                        goto cleanup;
                    }
                }
                if (pending_count != callee->param_count) {
                    fail_validation(result, TTAC_TV_CALL_01,
                                    "call argument count disagrees with function signature",
                                    func->name, cur_block->label, callee->name);
                    goto cleanup;
                }
                formal = callee->params;
                for (arg_idx = 0; arg_idx < pending_count; arg_idx++, formal = formal->next) {
                    if (!ttac_type_equal(pending_params[arg_idx]->op_type, formal->type)) {
                        fail_validation(result, TTAC_TV_CALL_01,
                                        "param argument type disagrees with formal parameter signature",
                                        func->name, cur_block->label, callee->name);
                        goto cleanup;
                    }
                }
                pending_count = 0;
                break;
            }

            case TTAC_OP_VOLATILE_LOAD16:
                if (inst->result.kind != TTAC_OPERAND_TEMP ||
                    inst->result.type.kind != TTAC_TYPE_I32 ||
                    inst->operand_count != 1) {
                    fail_validation(result, TTAC_TV_EFFECT_01,
                                    "volatile_load16 requires an i32 result and 1 i32 address operand",
                                    func->name, cur_block->label, inst->result.name);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_EFFECT_01,
                                    "volatile_load16 address operand must have type i32",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                if (inst->operands[0].kind == TTAC_OPERAND_CONST &&
                    (ttac_const_bits(inst->operands[0].type, inst->operands[0].const_value) & 1u) != 0) {
                    fail_validation(result, TTAC_TV_EFFECT_01,
                                    "constant volatile_load16 address must be 2-byte aligned (even)",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                break;

            case TTAC_OP_VOLATILE_STORE16:
                if (inst->result.kind != TTAC_OPERAND_NONE || inst->operand_count != 2) {
                    fail_validation(result, TTAC_TV_EFFECT_01,
                                    "volatile_store16 takes 2 operands and produces no result",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result) ||
                    !check_value_operand(inst->operands[1], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I32 ||
                    inst->operands[1].type.kind != TTAC_TYPE_I32) {
                    fail_validation(result, TTAC_TV_EFFECT_01,
                                    "volatile_store16 address and value operands must both be i32",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (inst->operands[0].kind == TTAC_OPERAND_CONST &&
                    (ttac_const_bits(inst->operands[0].type, inst->operands[0].const_value) & 1u) != 0) {
                    fail_validation(result, TTAC_TV_EFFECT_01,
                                    "constant volatile_store16 address must be 2-byte aligned (even)",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                break;

            case TTAC_OP_BR:
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (inst->operands[0].type.kind != TTAC_TYPE_I1) {
                    fail_validation(result, TTAC_TV_CFG_01,
                                    "br condition operand must have type i1",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_JMP:
                break;

            case TTAC_OP_RET:
                if (inst->result.kind != TTAC_OPERAND_NONE || inst->operand_count != 1 ||
                    func->return_type.kind == TTAC_TYPE_VOID ||
                    !ttac_type_equal(inst->op_type, func->return_type)) {
                    fail_validation(result, TTAC_TV_CFG_03,
                                    "ret suffix disagrees with enclosing function return type",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                if (!check_value_operand(inst->operands[0], b_idx, i_idx, defs, def_count,
                                         &cfg, func, cur_block, result))
                    goto cleanup;
                if (!ttac_type_equal(inst->operands[0].type, func->return_type)) {
                    fail_validation(result, TTAC_TV_CFG_03,
                                    "ret value type disagrees with enclosing function return type",
                                    func->name, cur_block->label, inst->operands[0].name);
                    goto cleanup;
                }
                break;

            case TTAC_OP_RETVOID:
                if (inst->result.kind != TTAC_OPERAND_NONE || inst->operand_count != 0 ||
                    func->return_type.kind != TTAC_TYPE_VOID) {
                    fail_validation(result, TTAC_TV_CFG_03,
                                    "retvoid is only valid in void functions",
                                    func->name, cur_block->label, NULL);
                    goto cleanup;
                }
                break;
            }
        }
        if (pending_count != 0) {
            fail_validation(result, TTAC_TV_CALL_02,
                            "dangling param sequence at end of basic block without call",
                            func->name, cur_block->label, NULL);
            goto cleanup;
        }
    }

    /* 6. MiniC 规范化模式附加检查：标量形参局部对象化（TV-NORM-02） */
    if (mode == TTAC_VALIDATE_MINIC_CANONICAL) {
        const TtacBlock *entry_block = blocks[0];
        for (param = func->params; param != NULL; param = param->next) {
            const char *local_name = param->source_name;
            FunctionValueDef *pdef;
            if (local_name == NULL || local_name == param->name) {
                if (strncmp(param->name, "arg.", 4) == 0 && param->name[4] != '\0')
                    local_name = param->name + 4;
            }
            if (param->type.kind == TTAC_TYPE_ADDR) {
                if (param->type.target_is_array) {
                    fail_validation(result, TTAC_TV_NORM_02,
                                    "MiniC array parameter must lower to addr<T>, not addr<array[N] of T>",
                                    func->name, NULL, param->name);
                    goto cleanup;
                }
                continue;
            }
            /* 标量形参：必须有同类型 local &name，且 %arg.name 只在 entry 的对应 store 中出现一次。 */
            local = find_local(func, local_name);
            pdef = find_value_def(defs, def_count, param->name);
            if (local == NULL || !ttac_type_equal(local->type, param->type) ||
                pdef == NULL || pdef->use_count != 1) {
                fail_validation(result, TTAC_TV_NORM_02,
                                "scalar parameter must be local-objectified and stored once in entry",
                                func->name, entry_block->label, param->name);
                goto cleanup;
            }
            {
                const TtacInst *inst;
                bool matched_store = false;
                for (inst = entry_block->first_inst; inst != NULL; inst = inst->next) {
                    if (inst->opcode == TTAC_OP_STORE &&
                        inst->operands[0].kind == TTAC_OPERAND_PARAM &&
                        strcmp(inst->operands[0].name, param->name) == 0 &&
                        inst->operands[1].kind == TTAC_OPERAND_LOCAL_ADDR &&
                        strcmp(inst->operands[1].name, local_name) == 0) {
                        matched_store = true;
                        break;
                    }
                }
                if (!matched_store) {
                    fail_validation(result, TTAC_TV_NORM_02,
                                    "scalar parameter %arg.name may only initialize its local slot in entry",
                                    func->name, entry_block->label, param->name);
                    goto cleanup;
                }
            }
        }
    }

    ok = true;

cleanup:
    if (cfg_ready) cfg_dom_destroy(&cfg);
    free(pending_params);
    free(blocks);
    free(defs);
    return ok;
}

/* ---------- 模块级主入口 ---------- */
bool ttac_module_validate_mode(const TtacModule *module,
                               TtacValidationMode mode,
                               TtacValidationResult *result)
{
    ModuleSymbolEntry *mod_syms = NULL;
    size_t mod_sym_cap;
    size_t mod_sym_count = 0;
    const TtacGlobal *global;
    const TtacFunction *func;
    size_t main_def_count = 0;
    bool ok = false;

    if (result != NULL) {
        *result = (TtacValidationResult){TTAC_VALID_OK, "OK", NULL, NULL, NULL, NULL};
    }
    if (module == NULL) {
        return fail_validation(result, TTAC_INVALID_STRUCTURE,
                               "TTAC module pointer is NULL", NULL, NULL, NULL);
    }
    if (module->name != NULL && !ttac_is_valid_bare_name(module->name)) {
        return fail_validation(result, TTAC_INVALID_STRUCTURE,
                               "invalid TTAC module header name", NULL, NULL, module->name);
    }

    mod_sym_cap = module->global_count + module->function_count + 1;
    mod_syms = calloc(mod_sym_cap, sizeof(*mod_syms));
    if (mod_syms == NULL) {
        return fail_validation(result, TTAC_INVALID_STRUCTURE,
                               "out of memory while building module symbol table",
                               NULL, NULL, NULL);
    }

    /* 1. 检查全局对象与初始化器（TV-NAME-03, TV-INIT-01..04, TV-TYPE-04） */
    for (global = module->globals; global != NULL; global = global->next) {
        if (!ttac_is_valid_bare_name(global->name)) {
            fail_validation(result, TTAC_INVALID_STRUCTURE,
                            "invalid global object @name", NULL, NULL, global->name);
            goto cleanup;
        }
        if (!ttac_type_is_object(global->type)) {
            fail_validation(result, TTAC_TV_TYPE_01,
                            "global declaration requires a valid integer or array object type",
                            NULL, NULL, global->name);
            goto cleanup;
        }
        if (find_module_symbol(mod_syms, mod_sym_count, global->name) != NULL) {
            fail_validation(result, TTAC_TV_NAME_03,
                            "duplicate module-level @name symbol",
                            NULL, NULL, global->name);
            goto cleanup;
        }

        if (global->init_kind == TTAC_GLOBAL_INIT_ZERO) {
            /* 合法零初始化，对标量与整个数组均成立（TV-INIT-01, TV-INIT-04）。 */
        } else if (global->init_kind == TTAC_GLOBAL_INIT_CONST) {
            if (mode != TTAC_VALIDATE_GENERIC) {
                fail_validation(result, TTAC_TV_INIT_02,
                                "MiniC canonical/optimized TTAC requires 'zero' initializer for every global",
                                NULL, NULL, global->name);
                goto cleanup;
            }
            if (global->type.kind == TTAC_TYPE_ARRAY) {
                fail_validation(result, TTAC_TV_INIT_03,
                                "array global objects cannot use non-zero constant initializers",
                                NULL, NULL, global->name);
                goto cleanup;
            }
            if (global->init_const.kind != TTAC_OPERAND_CONST ||
                !ttac_type_equal(global->init_const.type, global->type)) {
                fail_validation(result, TTAC_TV_INIT_03,
                                "global scalar constant initializer type must match global object type",
                                NULL, NULL, global->name);
                goto cleanup;
            }
            if (!ttac_const_in_range(global->init_const.type, global->init_const.const_value)) {
                fail_validation(result, TTAC_TV_TYPE_04,
                                "global constant initializer value is outside permitted width range",
                                NULL, NULL, global->name);
                goto cleanup;
            }
        } else {
            fail_validation(result,
                            mode == TTAC_VALIDATE_GENERIC ? TTAC_TV_INIT_01 : TTAC_TV_INIT_02,
                            "missing or invalid global object initializer",
                            NULL, NULL, global->name);
            goto cleanup;
        }

        mod_syms[mod_sym_count++] = (ModuleSymbolEntry){global->name, global, NULL, false};
    }

    /* 2. 检查模块级函数符号、签名与特殊函数约束（TV-NAME-03, TV-CALL-01/03/04） */
    for (func = module->functions; func != NULL; func = func->next) {
        ModuleSymbolEntry *existing;
        const TtacParam *param;

        if (!ttac_is_valid_bare_name(func->name)) {
            fail_validation(result, TTAC_INVALID_STRUCTURE,
                            "invalid function @name", func->name, NULL, func->name);
            goto cleanup;
        }
        if (!is_valid_return_type(func->return_type)) {
            fail_validation(result, TTAC_TV_CALL_03,
                            "function return type must be void or i8/i16/i32",
                            func->name, NULL, func->name);
            goto cleanup;
        }
        for (param = func->params; param != NULL; param = param->next) {
            if (!is_valid_param_type(param->type)) {
                fail_validation(result, TTAC_TV_CALL_03,
                                "parameter type must be i8/i16/i32 or addr<object>",
                                func->name, NULL, param->name);
                goto cleanup;
            }
        }
        if (!func->is_definition && (func->locals != NULL || func->blocks != NULL)) {
            fail_validation(result, TTAC_INVALID_STRUCTURE,
                            "function declaration cannot carry local declarations or basic blocks",
                            func->name, NULL, func->name);
            goto cleanup;
        }

        if (strcmp(func->name, "main") == 0) {
            if (func->return_type.kind != TTAC_TYPE_VOID || func->param_count != 0) {
                fail_validation(result, TTAC_TV_CALL_04,
                                "@main must have signature () -> void",
                                func->name, NULL, func->name);
                goto cleanup;
            }
            if (func->is_definition) main_def_count++;
        } else if (is_interrupt_name(func->name)) {
            if (func->return_type.kind != TTAC_TYPE_VOID || func->param_count != 0) {
                fail_validation(result, TTAC_TV_CALL_04,
                                "interrupt handler must have signature () -> void",
                                func->name, NULL, func->name);
                goto cleanup;
            }
        }

        existing = find_module_symbol_mut(mod_syms, mod_sym_count, func->name);
        if (existing != NULL) {
            if (existing->global != NULL) {
                fail_validation(result, TTAC_TV_NAME_03,
                                "function @name collides with a global object @name",
                                func->name, NULL, func->name);
                goto cleanup;
            }
            if (func->is_definition && existing->has_definition) {
                fail_validation(result, TTAC_TV_NAME_03,
                                "duplicate function definition for the same @name",
                                func->name, NULL, func->name);
                goto cleanup;
            }
            if (!signatures_compatible(existing->function, func)) {
                fail_validation(result, TTAC_TV_CALL_01,
                                "incompatible declaration/definition signatures for function @name",
                                func->name, NULL, func->name);
                goto cleanup;
            }
            if (func->is_definition) {
                existing->function = func;
                existing->has_definition = true;
            }
        } else {
            mod_syms[mod_sym_count++] = (ModuleSymbolEntry){
                func->name, NULL, func, func->is_definition
            };
        }
    }

    if (main_def_count != 1) {
        fail_validation(result, TTAC_TV_CALL_04,
                        "module must define exactly one @main() -> void",
                        "main", NULL, "main");
        goto cleanup;
    }

    /* 3. 逐个验证所有函数定义 */
    for (func = module->functions; func != NULL; func = func->next) {
        if (func->is_definition) {
            if (!validate_function_def(func, mode, mod_syms, mod_sym_count, result))
                goto cleanup;
        }
    }

    ok = true;

cleanup:
    free(mod_syms);
    return ok;
}

bool ttac_module_validate(const TtacContext *context,
                          TtacValidationResult *result)
{
    if (context == NULL) {
        return fail_validation(result, TTAC_INVALID_STRUCTURE,
                               "TTAC context pointer is NULL", NULL, NULL, NULL);
    }
    return ttac_module_validate_mode(context->module, context->validation_mode, result);
}
