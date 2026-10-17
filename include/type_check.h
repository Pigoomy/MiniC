/**
 * MiniC 类型、常量事实与边界转换
 *
 * 类型和值类别分开保存；提升/窄化记录在父节点的使用边上，不改写声明类型。
 * 不分配目标栈槽，不选择 RV32 指令，也不执行优化或可选确定赋值分析。
 */
#ifndef MINIC_TYPE_CHECK_H
#define MINIC_TYPE_CHECK_H
#include "name_resolution.h"

/* 为保留的旧驱动提供兼容名称；所有配置均检查完整基础语言。 */
typedef enum LanguageProfile { PROFILE_BASIC, PROFILE_STANDARD, PROFILE_ADVANCED } LanguageProfile;
typedef enum StaticValueCategory {
    STATIC_VALUE_INVALID, STATIC_VALUE_NONE, STATIC_VALUE_RVALUE,
    STATIC_VALUE_LVALUE, STATIC_VALUE_ARRAY, STATIC_VALUE_MMIO_LOCATION,
    STATIC_VALUE_ADDRESS
} StaticValueCategory;

typedef enum StaticConversionKind {
    STATIC_READ_I32, STATIC_SEXT_I8_I32, STATIC_SEXT_I16_I32,
    STATIC_TRUNC_I32_I8, STATIC_TRUNC_I32_I16,
    STATIC_ARRAY_ADDRESS, STATIC_ARRAY_FORWARD, STATIC_VOLATILE_LOW16
} StaticConversionKind;

typedef struct StaticConversion {
    const AstNode *expression;
    StaticConversionKind kind;
    struct StaticConversion *next;
} StaticConversion;

typedef struct StaticFlowSummary {
    bool available;
    bool can_fallthrough;
    bool can_break;                  /* 只指向当前最内层循环，循环节点会消费它。 */
    bool can_continue;
    bool can_return;
} StaticFlowSummary;

typedef struct StaticNodeInfo {
    const AstNode *node;
    AstTypeSpec type;
    StaticValueCategory category;
    bool valid;
    bool constant_known;
    uint32_t constant_bits;          /* 用无符号位模式实现 MiniC 的 32 位运算。 */
    uint32_t array_length;
    uint64_t object_bytes;           /* 逻辑大小，不等于已分配目标存储。 */
    bool zero_initialized;
    bool volatile_access;
    bool address_known;
    uint32_t address_bits;
    bool implicit_retvoid;
    StaticConversion *conversions;
    StaticConversion *conversions_tail;
    StaticFlowSummary flow;
} StaticNodeInfo;

typedef struct StaticAnalysisContext {
    AstContext storage;
    const AstContext *ast;
    const NameResolutionContext *names;
    const PortCatalog *ports;
    LanguageProfile profile;
    StaticNodeInfo *nodes;
    size_t node_count;
    SemanticDiagnostics diagnostics;
    unsigned completed_passes;
    bool failed;
} StaticAnalysisContext;

/* 即使初始化失败，也允许 destroy；不得对未销毁的已用上下文重复 init。 */
bool static_analysis_context_init(StaticAnalysisContext *context, const AstContext *ast,
                                  const NameResolutionContext *names, const PortCatalog *ports,
                                  LanguageProfile profile, size_t block_size);
void static_analysis_context_destroy(StaticAnalysisContext *context);
bool static_check_pass_a(StaticAnalysisContext *context);
bool static_check_pass_b(StaticAnalysisContext *context);
/* 依次运行全部必做遍次；普通诊断不短路，资源失败才中止。
 * false 时用 failed 区分资源失败；名称诊断仍由 names 单独拥有。
 */
bool static_analysis_run(StaticAnalysisContext *context);
const StaticNodeInfo *static_node_info(const StaticAnalysisContext *context, const AstNode *node);
size_t static_diagnostic_count(const StaticAnalysisContext *context);
bool static_diagnostics_print(FILE *stream, const AstContext *ast,
                               const StaticAnalysisContext *context);
const char *static_value_category_name(StaticValueCategory category);
const char *static_conversion_name(StaticConversionKind kind);
#endif
