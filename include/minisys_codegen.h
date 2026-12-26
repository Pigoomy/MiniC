/**
 * Minisys-RV（RV32IMC + Zicsr）目标代码生成与架构相关优化接口
 *
 * 严格遵循《MiniC-Minisys-RV 课程 ABI 规范 v1.0》与《Minisys-RV SoC 硬件规范 v1.0》：
 *   - 支持零优化固定栈槽教学基线（-O0）与四项可独立开关的 RV32 架构优化：
 *       1. MINISYS_BOPT_REG_ALLOC  ：基本块内精确末次使用寄存器分配 + 无读取局部槽消去
 *       2. MINISYS_BOPT_IMM_FOLD   ：12 位有符号立即数折叠 + x0 负偏移单指令直访 MMIO
 *       3. MINISYS_BOPT_LEAF_FRAME ：叶函数省略 ra 保存槽与零栈帧 sp 调整
 *       4. MINISYS_BOPT_SCHED      ：面向 5 级流水线单周期 Load-Use 冒险的局部指令调度
 *   - 算术乘除/取余直接映射至硬件 RV32M（mul / div / rem）指令；
 *   - 支持输出结构化机器表示（--dump-machine）、独立汇编（--emit-asm）与含 _start 及
 *     0x0000_0100 M-Mode Trap 现场保护分发包装的完整系统汇编（--emit-system-asm）。
 */
#ifndef MINIC_MINISYS_CODEGEN_H
#define MINIC_MINISYS_CODEGEN_H

#include "ttac.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MINISYS_TEXT_BASE        UINT32_C(0x00000000)
#define MINISYS_TRAP_VECTOR      UINT32_C(0x00000100)
#define MINISYS_DATA_BASE        UINT32_C(0x00000100)
#define MINISYS_IMEM_BYTES       UINT32_C(0x00010000)
#define MINISYS_DMEM_BYTES       UINT32_C(0x00010000)
#define MINISYS_INITIAL_SP       UINT32_C(0x00010000)
#define MINISYS_STACK_GUARD      UINT32_C(0x00000100)

typedef enum MinisysBackendOptFlags {
    MINISYS_BOPT_NONE       = 0u,
    MINISYS_BOPT_REG_ALLOC  = 1u << 0,
    MINISYS_BOPT_IMM_FOLD   = 1u << 1,
    MINISYS_BOPT_LEAF_FRAME = 1u << 2,
    MINISYS_BOPT_SCHED      = 1u << 3,
    MINISYS_BOPT_RVC        = 1u << 4,
    MINISYS_BOPT_ALL        = (1u << 5) - 1u
} MinisysBackendOptFlags;

typedef struct MinisysMemoryMap {
    uint32_t text_base;
    uint32_t trap_vector;
    uint32_t data_base;
    uint32_t imem_bytes;
    uint32_t dmem_bytes;
    uint32_t initial_sp;
    uint32_t stack_guard;
} MinisysMemoryMap;

typedef struct MinisysCodegenStats {
    size_t functions_emitted;
    size_t leaf_frames_elided;
    size_t reg_allocated_temps;
    size_t dead_locals_elided;
    size_t imm_folded_ops;
    size_t direct_mmio_ops;
    size_t load_use_scheduled;
    size_t total_rv_instructions;
} MinisysCodegenStats;

MinisysMemoryMap minisys_memory_map_default(void);
bool minisys_parse_backend_opt_flags(const char *spec, unsigned *flags_out);
bool minisys_codegen_stats_print(FILE *stream, const MinisysCodegenStats *stats);

bool minisys_codegen_print_structured_ex(FILE *stream, const TtacModule *module,
                                         unsigned backend_opt_flags,
                                         MinisysCodegenStats *stats_out);
bool minisys_codegen_print_structured(FILE *stream, const TtacModule *module);

bool minisys_codegen_print_assembly_ex(FILE *stream, const TtacModule *module,
                                       uint32_t data_base_address,
                                       unsigned backend_opt_flags,
                                       MinisysCodegenStats *stats_out);
bool minisys_codegen_print_assembly(FILE *stream, const TtacModule *module,
                                    uint32_t data_base_address);

bool minisys_codegen_print_system_assembly_ex(FILE *stream, const TtacModule *module,
                                              const MinisysMemoryMap *map,
                                              unsigned backend_opt_flags,
                                              MinisysCodegenStats *stats_out);
bool minisys_codegen_print_system_assembly(FILE *stream, const TtacModule *module,
                                           const MinisysMemoryMap *map);

#endif /* MINIC_MINISYS_CODEGEN_H */
