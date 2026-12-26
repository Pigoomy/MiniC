/**
 * MiniC 机器无关 TTAC 局部优化接口
 *
 * 按照课程局部优化架构实现五项可独立开关的平台无关优化：
 *   1. TTAC_OPT_MEM_FORWARD ：基本块内局部标量对象存储前向传播（Store-to-Load Forwarding）
 *   2. TTAC_OPT_CONST_FOLD  ：精确 32 位补码常量折叠与安全代数/移位化简
 *   3. TTAC_OPT_COPY_PROP   ：复制传播（Copy Propagation）
 *   4. TTAC_OPT_CSE         ：基于带类型局部值编号（LVN）的公共子表达式消除
 *   5. TTAC_OPT_DCE         ：保持可观察副作用与动态除零安全的迭代死代码消除
 *
 * 优化严格遵守 TV-EFFECT-03 与第 13 章顺序边界：绝不删除、合并或跨越屏障重排
 * volatile_load16 / volatile_store16、函数调用及可能触发动态除零的 sdiv/srem。
 */
#ifndef MINIC_TTAC_OPT_H
#define MINIC_TTAC_OPT_H

#include "ttac.h"

typedef enum TtacOptFlags {
    TTAC_OPT_NONE        = 0u,
    TTAC_OPT_MEM_FORWARD = 1u << 0,
    TTAC_OPT_CONST_FOLD  = 1u << 1,
    TTAC_OPT_COPY_PROP   = 1u << 2,
    TTAC_OPT_CSE         = 1u << 3,
    TTAC_OPT_DCE         = 1u << 4,
    TTAC_OPT_ALL         = (1u << 5) - 1u
} TtacOptFlags;

typedef struct TtacOptStats {
    size_t mem_forwarded;
    size_t const_folded;
    size_t copies_propagated;
    size_t cse_eliminated;
    size_t dce_removed;
    size_t algebraic_simplified;
    size_t rounds;
} TtacOptStats;

/**
 * ttac_parse_opt_flags: 解析逗号分隔的优化开关文本（例如 "all"、"none"、"const-fold,dce"）
 *
 * 支持的名称：all, none, mem-forward, const-fold, copy-prop, cse, dce
 */
bool ttac_parse_opt_flags(const char *spec, unsigned *flags_out);

/**
 * ttac_optimize_module: 对已通过合法性验证的 TTAC 模块执行指定局部优化
 *
 * 优化成功后自动将 context->validation_mode 切换为 TTAC_VALIDATE_MINIC_OPTIMIZED
 * （当原模式为 TTAC_VALIDATE_MINIC_CANONICAL 时），以便后续验证器按优化后不变量校验。
 */
bool ttac_optimize_module(TtacContext *context, unsigned flags, TtacOptStats *stats_out);

bool ttac_opt_stats_print(FILE *stream, const TtacOptStats *stats);

#endif /* MINIC_TTAC_OPT_H */
