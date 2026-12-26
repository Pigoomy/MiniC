/**
 * MiniC 带类型三地址中间代码（TTAC v0.27）数据结构与规范化文本打印实现
 */
#include "ttac.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---------- 内部格式化辅助 ---------- */
static const char *arena_printf(AstContext *arena, const char *format, ...)
{
    va_list args;
    va_list copy;
    int length;
    char *buffer;

    if (arena == NULL || format == NULL) return NULL;
    va_start(args, format);
    va_copy(copy, args);
    length = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (length < 0) {
        va_end(copy);
        arena->failed = true;
        return NULL;
    }
    buffer = ast_context_alloc(arena, (size_t)length + 1);
    if (buffer == NULL) {
        va_end(copy);
        return NULL;
    }
    if (vsnprintf(buffer, (size_t)length + 1, format, copy) != length) {
        va_end(copy);
        arena->failed = true;
        return NULL;
    }
    va_end(copy);
    return buffer;
}

bool ttac_is_valid_bare_name(const char *name)
{
    const unsigned char *cursor;
    if (name == NULL || name[0] == '\0') return false;
    cursor = (const unsigned char *)name;
    if (!(isalpha(*cursor) || *cursor == '_')) return false;
    for (++cursor; *cursor != '\0'; ++cursor) {
        if (!(isalnum(*cursor) || *cursor == '_' || *cursor == '.')) return false;
    }
    return true;
}

/* ---------- 类型系统 ---------- */
TtacType ttac_type_invalid(void)
{
    return (TtacType){TTAC_TYPE_INVALID, TTAC_TYPE_INVALID, false, 0};
}

TtacType ttac_type_void(void)
{
    return (TtacType){TTAC_TYPE_VOID, TTAC_TYPE_INVALID, false, 0};
}

TtacType ttac_type_i1(void)
{
    return (TtacType){TTAC_TYPE_I1, TTAC_TYPE_INVALID, false, 0};
}

TtacType ttac_type_i8(void)
{
    return (TtacType){TTAC_TYPE_I8, TTAC_TYPE_INVALID, false, 0};
}

TtacType ttac_type_i16(void)
{
    return (TtacType){TTAC_TYPE_I16, TTAC_TYPE_INVALID, false, 0};
}

TtacType ttac_type_i32(void)
{
    return (TtacType){TTAC_TYPE_I32, TTAC_TYPE_INVALID, false, 0};
}

TtacType ttac_type_from_ast(AstTypeSpec spec)
{
    switch (spec) {
    case AST_TYPE_VOID: return ttac_type_void();
    case AST_TYPE_CHAR: return ttac_type_i8();
    case AST_TYPE_SHORT: return ttac_type_i16();
    case AST_TYPE_INT: return ttac_type_i32();
    }
    return ttac_type_invalid();
}

TtacType ttac_type_array(TtacTypeKind element, uint32_t length)
{
    return (TtacType){TTAC_TYPE_ARRAY, element, false, length};
}

TtacType ttac_type_addr(TtacType object_type)
{
    if (object_type.kind == TTAC_TYPE_ARRAY) {
        return (TtacType){TTAC_TYPE_ADDR, object_type.element, true, object_type.array_length};
    }
    return (TtacType){TTAC_TYPE_ADDR, object_type.kind, false, 0};
}

TtacType ttac_type_pointee(TtacType address_type)
{
    if (address_type.kind != TTAC_TYPE_ADDR) return ttac_type_invalid();
    if (address_type.target_is_array) {
        return ttac_type_array(address_type.element, address_type.array_length);
    }
    return (TtacType){address_type.element, TTAC_TYPE_INVALID, false, 0};
}

bool ttac_type_equal(TtacType left, TtacType right)
{
    if (left.kind != right.kind || left.kind == TTAC_TYPE_INVALID) return false;
    if (left.kind == TTAC_TYPE_ARRAY) {
        return left.element == right.element && left.array_length == right.array_length;
    }
    if (left.kind == TTAC_TYPE_ADDR) {
        if (left.target_is_array != right.target_is_array || left.element != right.element) return false;
        return !left.target_is_array || left.array_length == right.array_length;
    }
    return true;
}

static bool is_integer_kind(TtacTypeKind kind)
{
    return kind == TTAC_TYPE_I8 || kind == TTAC_TYPE_I16 || kind == TTAC_TYPE_I32;
}

bool ttac_type_is_integer(TtacType type)
{
    return is_integer_kind(type.kind) && !type.target_is_array && type.array_length == 0;
}

bool ttac_type_is_scalar(TtacType type)
{
    return (type.kind == TTAC_TYPE_I1 || is_integer_kind(type.kind)) &&
           !type.target_is_array && type.array_length == 0;
}

bool ttac_type_is_object(TtacType type)
{
    if (ttac_type_is_integer(type)) return true;
    if (type.kind == TTAC_TYPE_ARRAY) {
        return is_integer_kind(type.element) &&
               type.array_length >= 1 && type.array_length <= (uint32_t)INT32_MAX;
    }
    return false;
}

bool ttac_type_is_value(TtacType type)
{
    if (ttac_type_is_scalar(type)) return true;
    if (type.kind == TTAC_TYPE_ADDR) return ttac_type_is_object(ttac_type_pointee(type));
    return false;
}

unsigned ttac_type_bit_width(TtacType type)
{
    switch (type.kind) {
    case TTAC_TYPE_I1: return 1;
    case TTAC_TYPE_I8: return 8;
    case TTAC_TYPE_I16: return 16;
    case TTAC_TYPE_I32:
    case TTAC_TYPE_ADDR: return 32;
    default: return 0;
    }
}

uint64_t ttac_type_byte_size(TtacType type)
{
    switch (type.kind) {
    case TTAC_TYPE_I8: return 1;
    case TTAC_TYPE_I16: return 2;
    case TTAC_TYPE_I32:
    case TTAC_TYPE_ADDR: return 4;
    case TTAC_TYPE_ARRAY: {
        TtacType elem = {type.element, TTAC_TYPE_INVALID, false, 0};
        return (uint64_t)type.array_length * ttac_type_byte_size(elem);
    }
    default: return 0;
    }
}

static const char *scalar_kind_text(TtacTypeKind kind)
{
    switch (kind) {
    case TTAC_TYPE_VOID: return "void";
    case TTAC_TYPE_I1: return "i1";
    case TTAC_TYPE_I8: return "i8";
    case TTAC_TYPE_I16: return "i16";
    case TTAC_TYPE_I32: return "i32";
    default: return NULL;
    }
}

bool ttac_type_print(FILE *stream, TtacType type)
{
    const char *text;
    if (stream == NULL) return false;
    switch (type.kind) {
    case TTAC_TYPE_VOID:
    case TTAC_TYPE_I1:
    case TTAC_TYPE_I8:
    case TTAC_TYPE_I16:
    case TTAC_TYPE_I32:
        text = scalar_kind_text(type.kind);
        return text != NULL && fputs(text, stream) >= 0;
    case TTAC_TYPE_ARRAY:
        text = scalar_kind_text(type.element);
        return text != NULL &&
               fprintf(stream, "array[%" PRIu32 "] of %s", type.array_length, text) >= 0;
    case TTAC_TYPE_ADDR:
        if (fputs("addr<", stream) < 0) return false;
        if (!ttac_type_print(stream, ttac_type_pointee(type))) return false;
        return fputc('>', stream) != EOF;
    case TTAC_TYPE_INVALID:
        break;
    }
    return false;
}

/* ---------- 操作数与常量位模式 ---------- */
TtacOperand ttac_operand_none(void)
{
    return (TtacOperand){TTAC_OPERAND_NONE, ttac_type_invalid(), NULL, 0, 0};
}

TtacOperand ttac_operand_temp(const char *name, uint32_t value_id, TtacType type)
{
    return (TtacOperand){TTAC_OPERAND_TEMP, type, name, 0, value_id};
}

TtacOperand ttac_operand_param(const char *name, uint32_t value_id, TtacType type)
{
    return (TtacOperand){TTAC_OPERAND_PARAM, type, name, 0, value_id};
}

TtacOperand ttac_operand_const(TtacType type, int64_t raw_value)
{
    return (TtacOperand){TTAC_OPERAND_CONST, type, NULL, raw_value, 0};
}

bool ttac_const_in_range(TtacType type, int64_t raw_value)
{
    if (!ttac_type_is_scalar(type)) return false;
    switch (type.kind) {
    case TTAC_TYPE_I1:
        return raw_value == 0 || raw_value == 1;
    case TTAC_TYPE_I8:
        return raw_value >= -128 && raw_value <= 255;
    case TTAC_TYPE_I16:
        return raw_value >= -32768 && raw_value <= 65535;
    case TTAC_TYPE_I32:
        return raw_value >= INT64_C(-2147483648) && raw_value <= INT64_C(4294967295);
    default:
        return false;
    }
}

uint32_t ttac_const_bits(TtacType type, int64_t raw_value)
{
    uint32_t bits = (uint32_t)((uint64_t)raw_value & UINT64_C(0xFFFFFFFF));
    switch (type.kind) {
    case TTAC_TYPE_I1: return bits & UINT32_C(1);
    case TTAC_TYPE_I8: return bits & UINT32_C(0xFF);
    case TTAC_TYPE_I16: return bits & UINT32_C(0xFFFF);
    case TTAC_TYPE_I32: return bits;
    default: return 0;
    }
}

int64_t ttac_const_canonical_value(TtacType type, int64_t raw_value)
{
    uint32_t bits = ttac_const_bits(type, raw_value);
    switch (type.kind) {
    case TTAC_TYPE_I1:
        return (int64_t)(bits & UINT32_C(1));
    case TTAC_TYPE_I8:
        return (bits & UINT32_C(0x80)) != 0 ? (int64_t)bits - INT64_C(256) : (int64_t)bits;
    case TTAC_TYPE_I16:
        return (bits & UINT32_C(0x8000)) != 0 ? (int64_t)bits - INT64_C(65536) : (int64_t)bits;
    case TTAC_TYPE_I32:
        return (bits & UINT32_C(0x80000000)) != 0
            ? (int64_t)bits - INT64_C(4294967296)
            : (int64_t)bits;
    default:
        return 0;
    }
}

TtacOperand ttac_operand_const_bits(TtacType type, uint32_t bits)
{
    int64_t canonical = ttac_const_canonical_value(type, (int64_t)bits);
    return ttac_operand_const(type, canonical);
}

TtacOperand ttac_operand_local_addr(const char *name, TtacType object_type)
{
    return (TtacOperand){TTAC_OPERAND_LOCAL_ADDR, ttac_type_addr(object_type), name, 0, 0};
}

TtacOperand ttac_operand_global_addr(const char *name, TtacType object_type)
{
    return (TtacOperand){TTAC_OPERAND_GLOBAL_ADDR, ttac_type_addr(object_type), name, 0, 0};
}

TtacOperand ttac_operand_func_sym(const char *name)
{
    return (TtacOperand){TTAC_OPERAND_FUNC_SYM, ttac_type_invalid(), name, 0, 0};
}

TtacOperand ttac_operand_label(const char *label)
{
    return (TtacOperand){TTAC_OPERAND_LABEL, ttac_type_invalid(), label, 0, 0};
}

bool ttac_operand_equal(TtacOperand left, TtacOperand right)
{
    if (left.kind != right.kind) return false;
    switch (left.kind) {
    case TTAC_OPERAND_NONE:
        return true;
    case TTAC_OPERAND_CONST:
        return ttac_type_equal(left.type, right.type) &&
               ttac_const_in_range(left.type, left.const_value) &&
               ttac_const_in_range(right.type, right.const_value) &&
               ttac_const_bits(left.type, left.const_value) ==
                   ttac_const_bits(right.type, right.const_value);
    case TTAC_OPERAND_TEMP:
    case TTAC_OPERAND_PARAM:
    case TTAC_OPERAND_LOCAL_ADDR:
    case TTAC_OPERAND_GLOBAL_ADDR:
        return left.name != NULL && right.name != NULL &&
               strcmp(left.name, right.name) == 0 &&
               ttac_type_equal(left.type, right.type);
    case TTAC_OPERAND_FUNC_SYM:
    case TTAC_OPERAND_LABEL:
        return left.name != NULL && right.name != NULL &&
               strcmp(left.name, right.name) == 0;
    }
    return false;
}

bool ttac_operand_is_value(TtacOperand operand)
{
    return operand.kind == TTAC_OPERAND_TEMP ||
           operand.kind == TTAC_OPERAND_PARAM ||
           operand.kind == TTAC_OPERAND_CONST;
}

bool ttac_operand_is_address(TtacOperand operand)
{
    if (operand.kind == TTAC_OPERAND_LOCAL_ADDR || operand.kind == TTAC_OPERAND_GLOBAL_ADDR) {
        return operand.type.kind == TTAC_TYPE_ADDR;
    }
    if (operand.kind == TTAC_OPERAND_TEMP || operand.kind == TTAC_OPERAND_PARAM) {
        return operand.type.kind == TTAC_TYPE_ADDR;
    }
    return false;
}

bool ttac_operand_print(FILE *stream, TtacOperand operand)
{
    if (stream == NULL) return false;
    switch (operand.kind) {
    case TTAC_OPERAND_TEMP:
    case TTAC_OPERAND_PARAM:
        if (operand.name == NULL || fprintf(stream, "%%%s:", operand.name) < 0) return false;
        return ttac_type_print(stream, operand.type);
    case TTAC_OPERAND_CONST: {
        int64_t canonical = ttac_const_in_range(operand.type, operand.const_value)
            ? ttac_const_canonical_value(operand.type, operand.const_value)
            : operand.const_value;
        if (fprintf(stream, "%" PRId64 ":", canonical) < 0) return false;
        return ttac_type_print(stream, operand.type);
    }
    case TTAC_OPERAND_LOCAL_ADDR:
        if (operand.name == NULL || fprintf(stream, "&%s:", operand.name) < 0) return false;
        return ttac_type_print(stream, operand.type);
    case TTAC_OPERAND_GLOBAL_ADDR:
        if (operand.name == NULL || fprintf(stream, "@%s:", operand.name) < 0) return false;
        return ttac_type_print(stream, operand.type);
    case TTAC_OPERAND_FUNC_SYM:
        return operand.name != NULL && fprintf(stream, "@%s", operand.name) >= 0;
    case TTAC_OPERAND_LABEL:
        return operand.name != NULL && fputs(operand.name, stream) >= 0;
    case TTAC_OPERAND_NONE:
        break;
    }
    return false;
}

/* ---------- 指令与操作码元数据 ---------- */
const char *ttac_opcode_name(TtacOpcode opcode)
{
    switch (opcode) {
    case TTAC_OP_COPY: return "copy";
    case TTAC_OP_LOAD: return "load";
    case TTAC_OP_STORE: return "store";
    case TTAC_OP_SEXT: return "sext";
    case TTAC_OP_ZEXT: return "zext";
    case TTAC_OP_TRUNC: return "trunc";
    case TTAC_OP_NEG: return "neg";
    case TTAC_OP_NOT: return "not";
    case TTAC_OP_ADD: return "add";
    case TTAC_OP_SUB: return "sub";
    case TTAC_OP_MUL: return "mul";
    case TTAC_OP_SDIV: return "sdiv";
    case TTAC_OP_SREM: return "srem";
    case TTAC_OP_AND: return "and";
    case TTAC_OP_OR: return "or";
    case TTAC_OP_XOR: return "xor";
    case TTAC_OP_SHL: return "shl";
    case TTAC_OP_ASHR: return "ashr";
    case TTAC_OP_LSHR: return "lshr";
    case TTAC_OP_ICMP: return "icmp";
    case TTAC_OP_TRUTH: return "truth";
    case TTAC_OP_LNOT: return "lnot";
    case TTAC_OP_INDEXADDR: return "indexaddr";
    case TTAC_OP_ARRAYDECAY: return "arraydecay";
    case TTAC_OP_PARAM: return "param";
    case TTAC_OP_CALL: return "call";
    case TTAC_OP_VOLATILE_LOAD16: return "volatile_load16";
    case TTAC_OP_VOLATILE_STORE16: return "volatile_store16";
    case TTAC_OP_BR: return "br";
    case TTAC_OP_JMP: return "jmp";
    case TTAC_OP_RET: return "ret";
    case TTAC_OP_RETVOID: return "retvoid";
    }
    return NULL;
}

const char *ttac_cmp_pred_name(TtacCmpPred predicate)
{
    switch (predicate) {
    case TTAC_CMP_EQ: return "eq";
    case TTAC_CMP_NE: return "ne";
    case TTAC_CMP_SLT: return "slt";
    case TTAC_CMP_SLE: return "sle";
    case TTAC_CMP_SGT: return "sgt";
    case TTAC_CMP_SGE: return "sge";
    }
    return NULL;
}

bool ttac_opcode_is_terminator(TtacOpcode opcode)
{
    return opcode == TTAC_OP_BR || opcode == TTAC_OP_JMP ||
           opcode == TTAC_OP_RET || opcode == TTAC_OP_RETVOID;
}

bool ttac_inst_print(FILE *stream, const TtacInst *inst)
{
    const char *op_name;
    if (stream == NULL || inst == NULL) return false;
    op_name = ttac_opcode_name(inst->opcode);
    if (op_name == NULL) return false;

    if (inst->result.kind != TTAC_OPERAND_NONE) {
        if (!ttac_operand_print(stream, inst->result)) return false;
        if (fputs(" = ", stream) < 0) return false;
    }

    switch (inst->opcode) {
    case TTAC_OP_COPY:
    case TTAC_OP_LOAD:
    case TTAC_OP_NEG:
    case TTAC_OP_NOT:
    case TTAC_OP_TRUTH:
    case TTAC_OP_LNOT:
    case TTAC_OP_ARRAYDECAY:
    case TTAC_OP_RET:
        if (fprintf(stream, "%s.", op_name) < 0) return false;
        if (!ttac_type_print(stream, inst->op_type)) return false;
        if (fputc(' ', stream) == EOF) return false;
        return ttac_operand_print(stream, inst->operands[0]);

    case TTAC_OP_STORE:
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
    case TTAC_OP_INDEXADDR:
        if (fprintf(stream, "%s.", op_name) < 0) return false;
        if (!ttac_type_print(stream, inst->op_type)) return false;
        if (fputc(' ', stream) == EOF) return false;
        if (!ttac_operand_print(stream, inst->operands[0])) return false;
        if (fputs(", ", stream) < 0) return false;
        return ttac_operand_print(stream, inst->operands[1]);

    case TTAC_OP_SEXT:
    case TTAC_OP_ZEXT:
    case TTAC_OP_TRUNC:
        if (fprintf(stream, "%s.", op_name) < 0) return false;
        if (!ttac_type_print(stream, inst->src_type)) return false;
        if (fputc('.', stream) == EOF) return false;
        if (!ttac_type_print(stream, inst->op_type)) return false;
        if (fputc(' ', stream) == EOF) return false;
        return ttac_operand_print(stream, inst->operands[0]);

    case TTAC_OP_ICMP: {
        const char *pred = ttac_cmp_pred_name(inst->cmp_pred);
        if (pred == NULL || fprintf(stream, "icmp.%s.", pred) < 0) return false;
        if (!ttac_type_print(stream, inst->op_type)) return false;
        if (fputc(' ', stream) == EOF) return false;
        if (!ttac_operand_print(stream, inst->operands[0])) return false;
        if (fputs(", ", stream) < 0) return false;
        return ttac_operand_print(stream, inst->operands[1]);
    }

    case TTAC_OP_PARAM:
        if (fprintf(stream, "param.%" PRIu32 " ", inst->index_or_argc) < 0) return false;
        if (!ttac_type_print(stream, inst->op_type)) return false;
        if (fputc(' ', stream) == EOF) return false;
        return ttac_operand_print(stream, inst->operands[0]);

    case TTAC_OP_CALL:
        if (fputs("call.", stream) < 0) return false;
        if (!ttac_type_print(stream, inst->op_type)) return false;
        if (fputc(' ', stream) == EOF) return false;
        if (!ttac_operand_print(stream, inst->operands[0])) return false;
        return fprintf(stream, ", argc=%" PRIu32, inst->index_or_argc) >= 0;

    case TTAC_OP_VOLATILE_LOAD16:
        if (fputs("volatile_load16 ", stream) < 0) return false;
        return ttac_operand_print(stream, inst->operands[0]);

    case TTAC_OP_VOLATILE_STORE16:
        if (fputs("volatile_store16 ", stream) < 0) return false;
        if (!ttac_operand_print(stream, inst->operands[0])) return false;
        if (fputs(", ", stream) < 0) return false;
        return ttac_operand_print(stream, inst->operands[1]);

    case TTAC_OP_BR:
        if (fputs("br ", stream) < 0) return false;
        if (!ttac_operand_print(stream, inst->operands[0])) return false;
        if (fputs(", ", stream) < 0) return false;
        if (!ttac_operand_print(stream, inst->operands[1])) return false;
        if (fputs(", ", stream) < 0) return false;
        return ttac_operand_print(stream, inst->operands[2]);

    case TTAC_OP_JMP:
        if (fputs("jmp ", stream) < 0) return false;
        return ttac_operand_print(stream, inst->operands[0]);

    case TTAC_OP_RETVOID:
        return fputs("retvoid", stream) >= 0;
    }
    return false;
}

/* ---------- 上下文与构造辅助 ---------- */
bool ttac_context_init(TtacContext *context, const AstContext *ast,
                       const NameResolutionContext *names,
                       const StaticAnalysisContext *analysis,
                       size_t block_size)
{
    if (context == NULL) return false;
    memset(context, 0, sizeof(*context));
    if (!ast_context_init(&context->storage, block_size)) return false;
    context->ast = ast;
    context->names = names;
    context->analysis = analysis;
    context->validation_mode = TTAC_VALIDATE_MINIC_CANONICAL;
    return true;
}

void ttac_context_destroy(TtacContext *context)
{
    if (context == NULL) return;
    ast_context_destroy(&context->storage);
    memset(context, 0, sizeof(*context));
}

TtacModule *ttac_module_create(TtacContext *context, const char *name)
{
    TtacModule *module;
    if (context == NULL || context->failed) return NULL;
    module = ast_context_alloc(&context->storage, sizeof(*module));
    if (module == NULL) {
        context->failed = true;
        return NULL;
    }
    memset(module, 0, sizeof(*module));
    if (name != NULL) {
        module->name = ast_context_strdup(&context->storage, name);
        if (module->name == NULL) {
            context->failed = true;
            return NULL;
        }
    }
    context->module = module;
    return module;
}

TtacGlobal *ttac_module_add_global(TtacContext *context, TtacModule *module,
                                   const char *name, const char *source_name,
                                   TtacType type, TtacGlobalInitKind init_kind,
                                   TtacOperand init_const, SourceSpan span)
{
    TtacGlobal *global;
    if (context == NULL || module == NULL || name == NULL || context->failed) return NULL;
    global = ast_context_alloc(&context->storage, sizeof(*global));
    if (global == NULL) {
        context->failed = true;
        return NULL;
    }
    memset(global, 0, sizeof(*global));
    global->name = ast_context_strdup(&context->storage, name);
    global->source_name = source_name != NULL
        ? ast_context_strdup(&context->storage, source_name)
        : global->name;
    if (global->name == NULL || global->source_name == NULL) {
        context->failed = true;
        return NULL;
    }
    global->type = type;
    global->init_kind = init_kind;
    global->init_const = init_const;
    global->span = span;
    if (module->globals_tail == NULL) module->globals = global;
    else module->globals_tail->next = global;
    module->globals_tail = global;
    module->global_count++;
    return global;
}

TtacFunction *ttac_module_add_function(TtacContext *context, TtacModule *module,
                                       const char *name, TtacType return_type,
                                       bool is_definition, SourceSpan span)
{
    TtacFunction *function;
    if (context == NULL || module == NULL || name == NULL || context->failed) return NULL;
    function = ast_context_alloc(&context->storage, sizeof(*function));
    if (function == NULL) {
        context->failed = true;
        return NULL;
    }
    memset(function, 0, sizeof(*function));
    function->name = ast_context_strdup(&context->storage, name);
    if (function->name == NULL) {
        context->failed = true;
        return NULL;
    }
    function->return_type = return_type;
    function->is_definition = is_definition;
    function->next_temp_number = 1;
    function->next_label_id = 1;
    function->next_logic_id = 1;
    function->span = span;
    if (module->functions_tail == NULL) module->functions = function;
    else module->functions_tail->next = function;
    module->functions_tail = function;
    module->function_count++;
    return function;
}

TtacParam *ttac_function_add_param(TtacContext *context, TtacFunction *function,
                                   const char *param_value_name,
                                   const char *source_name,
                                   TtacType type, SourceSpan span)
{
    TtacParam *param;
    if (context == NULL || function == NULL || param_value_name == NULL || context->failed)
        return NULL;
    if (function->next_value_id == UINT32_MAX) {
        context->failed = true;
        return NULL;
    }
    param = ast_context_alloc(&context->storage, sizeof(*param));
    if (param == NULL) {
        context->failed = true;
        return NULL;
    }
    memset(param, 0, sizeof(*param));
    param->name = ast_context_strdup(&context->storage, param_value_name);
    param->source_name = source_name != NULL
        ? ast_context_strdup(&context->storage, source_name)
        : param->name;
    if (param->name == NULL || param->source_name == NULL) {
        context->failed = true;
        return NULL;
    }
    param->type = type;
    param->value_id = function->next_value_id++;
    param->span = span;
    if (function->params_tail == NULL) function->params = param;
    else function->params_tail->next = param;
    function->params_tail = param;
    function->param_count++;
    return param;
}

TtacLocal *ttac_function_add_local(TtacContext *context, TtacFunction *function,
                                   const char *name, TtacType type,
                                   bool is_param_slot, bool is_compiler_temp,
                                   SourceSpan span)
{
    TtacLocal *local;
    if (context == NULL || function == NULL || name == NULL || context->failed) return NULL;
    local = ast_context_alloc(&context->storage, sizeof(*local));
    if (local == NULL) {
        context->failed = true;
        return NULL;
    }
    memset(local, 0, sizeof(*local));
    local->name = ast_context_strdup(&context->storage, name);
    if (local->name == NULL) {
        context->failed = true;
        return NULL;
    }
    local->type = type;
    local->is_param_slot = is_param_slot;
    local->is_compiler_temp = is_compiler_temp;
    local->span = span;
    if (function->locals_tail == NULL) function->locals = local;
    else function->locals_tail->next = local;
    function->locals_tail = local;
    function->local_count++;
    return local;
}

TtacBlock *ttac_function_add_block(TtacContext *context, TtacFunction *function,
                                   const char *label)
{
    TtacBlock *block;
    if (context == NULL || function == NULL || label == NULL || context->failed) return NULL;
    if (function->block_count >= UINT32_MAX) {
        context->failed = true;
        return NULL;
    }
    block = ast_context_alloc(&context->storage, sizeof(*block));
    if (block == NULL) {
        context->failed = true;
        return NULL;
    }
    memset(block, 0, sizeof(*block));
    block->label = ast_context_strdup(&context->storage, label);
    if (block->label == NULL) {
        context->failed = true;
        return NULL;
    }
    block->id = (uint32_t)function->block_count;
    if (function->blocks_tail == NULL) function->blocks = block;
    else function->blocks_tail->next = block;
    function->blocks_tail = block;
    function->block_count++;
    return block;
}

TtacOperand ttac_function_new_temp(TtacContext *context, TtacFunction *function,
                                   TtacType type)
{
    const char *name;
    uint32_t value_id;
    if (context == NULL || function == NULL || context->failed) return ttac_operand_none();
    if (function->next_value_id == UINT32_MAX || function->next_temp_number == UINT32_MAX) {
        context->failed = true;
        return ttac_operand_none();
    }
    name = arena_printf(&context->storage, "t%" PRIu32, function->next_temp_number++);
    if (name == NULL) {
        context->failed = true;
        return ttac_operand_none();
    }
    value_id = function->next_value_id++;
    return ttac_operand_temp(name, value_id, type);
}

const char *ttac_function_new_label(TtacContext *context, TtacFunction *function,
                                    const char *prefix, uint32_t group_id)
{
    const char *label;
    if (context == NULL || function == NULL || prefix == NULL || context->failed) return NULL;
    label = arena_printf(&context->storage, "%s.%" PRIu32, prefix, group_id);
    if (label == NULL) context->failed = true;
    return label;
}

void ttac_block_clear_insts(TtacBlock *block)
{
    if (block == NULL) return;
    block->first_inst = NULL;
    block->last_inst = NULL;
    block->inst_count = 0;
}

void ttac_block_link_inst(TtacBlock *block, TtacInst *inst)
{
    if (block == NULL || inst == NULL) return;
    inst->prev = block->last_inst;
    inst->next = NULL;
    if (block->last_inst == NULL) block->first_inst = inst;
    else block->last_inst->next = inst;
    block->last_inst = inst;
    block->inst_count++;
}

TtacInst *ttac_block_append_inst(TtacContext *context, TtacBlock *block,
                                 const TtacInst *prototype)
{
    TtacInst *inst;
    if (context == NULL || block == NULL || prototype == NULL || context->failed) return NULL;
    inst = ast_context_alloc(&context->storage, sizeof(*inst));
    if (inst == NULL) {
        context->failed = true;
        return NULL;
    }
    *inst = *prototype;
    ttac_block_link_inst(block, inst);
    return inst;
}

/* ---------- 规范化模块文本打印 ---------- */
static bool print_parameter_list(FILE *stream, const TtacFunction *function)
{
    const TtacParam *param;
    for (param = function->params; param != NULL; param = param->next) {
        if (param != function->params && fputs(", ", stream) < 0) return false;
        if (fprintf(stream, "%%%s:", param->name) < 0) return false;
        if (!ttac_type_print(stream, param->type)) return false;
    }
    return true;
}

static bool print_global_decl(FILE *stream, const TtacGlobal *global)
{
    if (fprintf(stream, "global @%s : ", global->name) < 0) return false;
    if (!ttac_type_print(stream, global->type)) return false;
    if (fputs(", ", stream) < 0) return false;
    if (global->init_kind == TTAC_GLOBAL_INIT_ZERO) {
        if (fputs("zero", stream) < 0) return false;
    } else if (global->init_kind == TTAC_GLOBAL_INIT_CONST) {
        if (!ttac_operand_print(stream, global->init_const)) return false;
    } else {
        return false;
    }
    return fputc('\n', stream) != EOF;
}

static bool print_function_decl(FILE *stream, const TtacFunction *function)
{
    if (fprintf(stream, "declare func @%s(", function->name) < 0) return false;
    if (!print_parameter_list(stream, function)) return false;
    if (fputs(") -> ", stream) < 0) return false;
    if (!ttac_type_print(stream, function->return_type)) return false;
    return fputc('\n', stream) != EOF;
}

static bool print_function_def(FILE *stream, const TtacFunction *function)
{
    const TtacLocal *local;
    const TtacBlock *block;
    if (fprintf(stream, "define func @%s(", function->name) < 0) return false;
    if (!print_parameter_list(stream, function)) return false;
    if (fputs(") -> ", stream) < 0) return false;
    if (!ttac_type_print(stream, function->return_type)) return false;
    if (fputs(" {\n", stream) < 0) return false;

    for (local = function->locals; local != NULL; local = local->next) {
        if (fprintf(stream, "local &%s : ", local->name) < 0) return false;
        if (!ttac_type_print(stream, local->type)) return false;
        if (fputc('\n', stream) == EOF) return false;
    }
    if (function->locals != NULL && function->blocks != NULL) {
        if (fputc('\n', stream) == EOF) return false;
    }

    for (block = function->blocks; block != NULL; block = block->next) {
        const TtacInst *inst;
        if (block != function->blocks && fputc('\n', stream) == EOF) return false;
        if (fprintf(stream, "%s:\n", block->label) < 0) return false;
        for (inst = block->first_inst; inst != NULL; inst = inst->next) {
            if (fputs("    ", stream) < 0) return false;
            if (!ttac_inst_print(stream, inst)) return false;
            if (fputc('\n', stream) == EOF) return false;
        }
    }
    return fputs("}\n", stream) >= 0;
}

bool ttac_module_print(FILE *stream, const TtacModule *module)
{
    const TtacGlobal *global;
    const TtacFunction *function;
    bool wrote_section = false;
    bool has_decls = false;

    if (stream == NULL || module == NULL) return false;

    if (module->name != NULL) {
        if (fprintf(stream, "module %s\n", module->name) < 0) return false;
        wrote_section = true;
    }

    if (module->globals != NULL) {
        if (wrote_section && fputc('\n', stream) == EOF) return false;
        for (global = module->globals; global != NULL; global = global->next) {
            if (!print_global_decl(stream, global)) return false;
        }
        wrote_section = true;
    }

    for (function = module->functions; function != NULL; function = function->next) {
        if (!function->is_definition) {
            if (!has_decls && wrote_section && fputc('\n', stream) == EOF) return false;
            has_decls = true;
            if (!print_function_decl(stream, function)) return false;
            wrote_section = true;
        }
    }

    for (function = module->functions; function != NULL; function = function->next) {
        if (function->is_definition) {
            if (wrote_section && fputc('\n', stream) == EOF) return false;
            if (!print_function_def(stream, function)) return false;
            wrote_section = true;
        }
    }

    return true;
}
