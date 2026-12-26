/**
 * MiniC 带类型三地址中间代码（TTAC v0.27）核心数据结构与规范化打印接口
 *
 * 所有模块、全局声明、函数、局部对象、基本块与指令均由 TtacContext 的 arena 统一拥有，
 * 不单独释放单个节点。打印格式严格遵循 TTAC v0.27 第 18-19 章词法与核心 EBNF，
 * 整数常量按对应位宽输出唯一带符号最短十进制补码文本（不含十六进制前缀）。
 */
#ifndef MINIC_TTAC_H
#define MINIC_TTAC_H

#include "type_check.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* ============================================================================
 * 第一部分：TTAC 类型系统
 * ============================================================================
 * 值类型直接按值传递，无需额外堆指针：
 *   - VOID / I1 / I8 / I16 / I32：标量或无返回类型；
 *   - ARRAY：一维定长数组 array[array_length] of element；
 *   - ADDR：地址类型 addr<element> 或 addr<array[array_length] of element>。
 */
typedef enum TtacTypeKind {
    TTAC_TYPE_INVALID = 0,
    TTAC_TYPE_VOID,
    TTAC_TYPE_I1,
    TTAC_TYPE_I8,
    TTAC_TYPE_I16,
    TTAC_TYPE_I32,
    TTAC_TYPE_ARRAY,
    TTAC_TYPE_ADDR
} TtacTypeKind;

typedef struct TtacType {
    TtacTypeKind kind;
    TtacTypeKind element;
    bool target_is_array;
    uint32_t array_length;
} TtacType;

TtacType ttac_type_invalid(void);
TtacType ttac_type_void(void);
TtacType ttac_type_i1(void);
TtacType ttac_type_i8(void);
TtacType ttac_type_i16(void);
TtacType ttac_type_i32(void);
TtacType ttac_type_from_ast(AstTypeSpec spec);
TtacType ttac_type_array(TtacTypeKind element, uint32_t length);
TtacType ttac_type_addr(TtacType object_type);
TtacType ttac_type_pointee(TtacType address_type);

bool ttac_type_equal(TtacType left, TtacType right);
bool ttac_type_is_integer(TtacType type); /* i8 / i16 / i32 */
bool ttac_type_is_scalar(TtacType type);  /* i1 / i8 / i16 / i32 */
bool ttac_type_is_object(TtacType type);  /* integer 或合法 array[N] of integer */
bool ttac_type_is_value(TtacType type);   /* scalar 或合法 addr<object> */
unsigned ttac_type_bit_width(TtacType type);
uint64_t ttac_type_byte_size(TtacType type);
bool ttac_type_print(FILE *stream, TtacType type);

/* ============================================================================
 * 第二部分：操作数与全局初始化器
 * ============================================================================
 * name 保存不含引导符（%、&、@）的 bare-name：
 *   - TTAC_OPERAND_TEMP：例如 "t1"，打印为 "%t1:<type>"；
 *   - TTAC_OPERAND_PARAM：例如 "arg.x"，打印为 "%arg.x:<type>"；
 *   - TTAC_OPERAND_LOCAL_ADDR：例如 "x"，打印为 "&x:addr<...>"；
 *   - TTAC_OPERAND_GLOBAL_ADDR：例如 "g"，打印为 "@g:addr<...>"；
 *   - TTAC_OPERAND_FUNC_SYM：例如 "sum"，打印为 "@sum"；
 *   - TTAC_OPERAND_LABEL：例如 "while.cond.1"，打印为 "while.cond.1"。
 *
 * 常量使用 int64_t 保存原始整数值，使验证器能够按 TV-TYPE-04 检测超界常量而不被静默截断；
 * 合法常量可通过 ttac_const_canonical_value / ttac_const_bits 取得规范补码值与 32 位位模式。
 */
typedef enum TtacOperandKind {
    TTAC_OPERAND_NONE = 0,
    TTAC_OPERAND_TEMP,
    TTAC_OPERAND_PARAM,
    TTAC_OPERAND_CONST,
    TTAC_OPERAND_LOCAL_ADDR,
    TTAC_OPERAND_GLOBAL_ADDR,
    TTAC_OPERAND_FUNC_SYM,
    TTAC_OPERAND_LABEL
} TtacOperandKind;

typedef struct TtacOperand {
    TtacOperandKind kind;
    TtacType type;
    const char *name;
    int64_t const_value;
    uint32_t value_id;
} TtacOperand;

TtacOperand ttac_operand_none(void);
TtacOperand ttac_operand_temp(const char *name, uint32_t value_id, TtacType type);
TtacOperand ttac_operand_param(const char *name, uint32_t value_id, TtacType type);
TtacOperand ttac_operand_const(TtacType type, int64_t raw_value);
TtacOperand ttac_operand_const_bits(TtacType type, uint32_t bits);
TtacOperand ttac_operand_local_addr(const char *name, TtacType object_type);
TtacOperand ttac_operand_global_addr(const char *name, TtacType object_type);
TtacOperand ttac_operand_func_sym(const char *name);
TtacOperand ttac_operand_label(const char *label);

bool ttac_const_in_range(TtacType type, int64_t raw_value);
uint32_t ttac_const_bits(TtacType type, int64_t raw_value);
int64_t ttac_const_canonical_value(TtacType type, int64_t raw_value);
bool ttac_operand_equal(TtacOperand left, TtacOperand right);
bool ttac_operand_is_value(TtacOperand operand);
bool ttac_operand_is_address(TtacOperand operand);
bool ttac_operand_print(FILE *stream, TtacOperand operand);

/* ============================================================================
 * 第三部分：操作码、比较谓词与指令
 * ============================================================================ */
typedef enum TtacOpcode {
    TTAC_OP_COPY = 0,
    TTAC_OP_LOAD,
    TTAC_OP_STORE,
    TTAC_OP_SEXT,
    TTAC_OP_ZEXT,
    TTAC_OP_TRUNC,
    TTAC_OP_NEG,
    TTAC_OP_NOT,
    TTAC_OP_ADD,
    TTAC_OP_SUB,
    TTAC_OP_MUL,
    TTAC_OP_SDIV,
    TTAC_OP_SREM,
    TTAC_OP_AND,
    TTAC_OP_OR,
    TTAC_OP_XOR,
    TTAC_OP_SHL,
    TTAC_OP_ASHR,
    TTAC_OP_LSHR,
    TTAC_OP_ICMP,
    TTAC_OP_TRUTH,
    TTAC_OP_LNOT,
    TTAC_OP_INDEXADDR,
    TTAC_OP_ARRAYDECAY,
    TTAC_OP_PARAM,
    TTAC_OP_CALL,
    TTAC_OP_VOLATILE_LOAD16,
    TTAC_OP_VOLATILE_STORE16,
    /* 基本块终结指令 */
    TTAC_OP_BR,
    TTAC_OP_JMP,
    TTAC_OP_RET,
    TTAC_OP_RETVOID
} TtacOpcode;

typedef enum TtacCmpPred {
    TTAC_CMP_EQ = 0,
    TTAC_CMP_NE,
    TTAC_CMP_SLT,
    TTAC_CMP_SLE,
    TTAC_CMP_SGT,
    TTAC_CMP_SGE
} TtacCmpPred;

const char *ttac_opcode_name(TtacOpcode opcode);
const char *ttac_cmp_pred_name(TtacCmpPred predicate);
bool ttac_opcode_is_terminator(TtacOpcode opcode);

typedef struct TtacInst {
    TtacOpcode opcode;
    TtacCmpPred cmp_pred;     /* 仅 TTAC_OP_ICMP 使用 */
    TtacType op_type;         /* 操作码主类型后缀（转换的目标类型、call/ret 类型等） */
    TtacType src_type;        /* 仅 sext/zext/trunc 的源类型后缀使用 */
    TtacOperand result;       /* 有结果时为 TTAC_OPERAND_TEMP，否则为 NONE */
    TtacOperand operands[3];  /* 按指令固定槽位保存输入值、地址、符号或标签 */
    uint32_t operand_count;
    uint32_t index_or_argc;   /* TTAC_OP_PARAM 的 1-based 序号，或 TTAC_OP_CALL 的 argc */
    SourceSpan span;
    struct TtacInst *prev;
    struct TtacInst *next;
} TtacInst;

bool ttac_inst_print(FILE *stream, const TtacInst *inst);

/* ============================================================================
 * 第四部分：基本块、局部对象、函数、全局声明与模块
 * ============================================================================ */
typedef struct TtacBlock {
    const char *label;
    uint32_t id;
    TtacInst *first_inst;
    TtacInst *last_inst;
    size_t inst_count;
    struct TtacBlock *next;
} TtacBlock;

typedef struct TtacParam {
    const char *name;         /* 形参值 bare-name，例如 "arg.x" */
    const char *source_name;  /* 源语言形参标识符，例如 "x" */
    TtacType type;            /* i8/i16/i32 或 addr<T> */
    uint32_t value_id;
    SourceSpan span;
    struct TtacParam *next;
} TtacParam;

typedef struct TtacLocal {
    const char *name;         /* 局部对象 bare-name，例如 "x" 或 "logic.1" */
    TtacType type;            /* 对象类型：i8/i16/i32 或 array[N] of T */
    bool is_param_slot;       /* 是否对应标量形参局部对象化槽位 */
    bool is_compiler_temp;    /* 是否为短路求值等编译器合成局部槽位 */
    SourceSpan span;
    struct TtacLocal *next;
} TtacLocal;

typedef struct TtacFunction {
    const char *name;         /* 模块级函数 bare-name，例如 "main" */
    TtacType return_type;     /* void 或 i8/i16/i32 */
    bool is_definition;       /* false => declare func, true => define func */
    TtacParam *params;
    TtacParam *params_tail;
    size_t param_count;
    TtacLocal *locals;
    TtacLocal *locals_tail;
    size_t local_count;
    TtacBlock *blocks;
    TtacBlock *blocks_tail;
    size_t block_count;
    uint32_t next_value_id;   /* 分配 %arg.* 与 %tN 的单调递增编号 */
    uint32_t next_temp_number;/* 用于打印稳定名称 %t1, %t2, ... */
    uint32_t next_label_id;   /* 用于生成稳定基本块标签编号 */
    uint32_t next_logic_id;   /* 用于生成 &logic.1 等编译器局部对象 */
    SourceSpan span;
    struct TtacFunction *next;
} TtacFunction;

typedef enum TtacGlobalInitKind {
    TTAC_GLOBAL_INIT_NONE = 0,
    TTAC_GLOBAL_INIT_ZERO,
    TTAC_GLOBAL_INIT_CONST,
    TTAC_GLOBAL_INIT_INVALID
} TtacGlobalInitKind;

typedef struct TtacGlobal {
    const char *name;         /* 模块级全局对象 bare-name（必要时已完成改编） */
    const char *source_name;  /* 源语言原始对象名 */
    TtacType type;            /* 对象类型 */
    TtacGlobalInitKind init_kind;
    TtacOperand init_const;   /* 仅通用模式下 TTAC_GLOBAL_INIT_CONST 使用 */
    SourceSpan span;
    struct TtacGlobal *next;
} TtacGlobal;

typedef struct TtacModule {
    const char *name;         /* 模块头名称，例如 "minic"；为 NULL 时省略模块头 */
    TtacGlobal *globals;
    TtacGlobal *globals_tail;
    size_t global_count;
    TtacFunction *functions;
    TtacFunction *functions_tail;
    size_t function_count;
} TtacModule;

typedef enum TtacValidationMode {
    TTAC_VALIDATE_MINIC_CANONICAL = 0,
    TTAC_VALIDATE_MINIC_OPTIMIZED,
    TTAC_VALIDATE_GENERIC
} TtacValidationMode;

typedef struct TtacContext {
    AstContext storage;
    const AstContext *ast;
    const NameResolutionContext *names;
    const StaticAnalysisContext *analysis;
    TtacModule *module;
    TtacValidationMode validation_mode;
    bool failed;
} TtacContext;

/* ============================================================================
 * 第五部分：上下文管理、IR 构造辅助与模块打印接口
 * ============================================================================ */
bool ttac_context_init(TtacContext *context, const AstContext *ast,
                       const NameResolutionContext *names,
                       const StaticAnalysisContext *analysis,
                       size_t block_size);
void ttac_context_destroy(TtacContext *context);

bool ttac_is_valid_bare_name(const char *name);

TtacModule *ttac_module_create(TtacContext *context, const char *name);
TtacGlobal *ttac_module_add_global(TtacContext *context, TtacModule *module,
                                   const char *name, const char *source_name,
                                   TtacType type, TtacGlobalInitKind init_kind,
                                   TtacOperand init_const, SourceSpan span);
TtacFunction *ttac_module_add_function(TtacContext *context, TtacModule *module,
                                       const char *name, TtacType return_type,
                                       bool is_definition, SourceSpan span);
TtacParam *ttac_function_add_param(TtacContext *context, TtacFunction *function,
                                   const char *param_value_name,
                                   const char *source_name,
                                   TtacType type, SourceSpan span);
TtacLocal *ttac_function_add_local(TtacContext *context, TtacFunction *function,
                                   const char *name, TtacType type,
                                   bool is_param_slot, bool is_compiler_temp,
                                   SourceSpan span);
TtacBlock *ttac_function_add_block(TtacContext *context, TtacFunction *function,
                                   const char *label);
TtacOperand ttac_function_new_temp(TtacContext *context, TtacFunction *function,
                                   TtacType type);
const char *ttac_function_new_label(TtacContext *context, TtacFunction *function,
                                    const char *prefix, uint32_t group_id);
TtacInst *ttac_block_append_inst(TtacContext *context, TtacBlock *block,
                                 const TtacInst *prototype);
void ttac_block_clear_insts(TtacBlock *block);
void ttac_block_link_inst(TtacBlock *block, TtacInst *inst);

bool ttac_module_print(FILE *stream, const TtacModule *module);

#endif /* MINIC_TTAC_H */
