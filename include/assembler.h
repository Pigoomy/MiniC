/**
 * Minisys-RV 两遍 RISC-V 汇编器接口（支持 RV32I + RV32M + Zicsr/M-Mode + 可选 RV32C 16 位压缩）
 *
 * 支持标准汇编伪操作（.text, .data, .org, .align/.balign, .globl, .word, .half, .byte,
 * .space/.zero, .asciz/.string, .option rvc/norvc）、完整 RISC-V 伪指令展开（li, la, mv,
 * not, neg, seqz/snez/sltz/sgtz, beqz/bnez/blez/bgez/bltz/bgtz, bgt/ble/bgtu/bleu, j, jr,
 * ret, call, csrr/csrw/csrs/csrc）、%hi/%lo 重定位修饰符以及不动点分支松弛 RV32C 自动压缩。
 */
#ifndef MINIC_ASSEMBLER_H
#define MINIC_ASSEMBLER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum MinisysAsmSection {
    MINISYS_SEC_TEXT = 0,
    MINISYS_SEC_DATA = 1
} MinisysAsmSection;

typedef struct MinisysAsmSymbol {
    char *name;
    MinisysAsmSection section;
    uint32_t offset;      /* 段内字节偏移 */
    uint32_t address;     /* 段基址 + 偏移 */
    bool is_global;
    bool defined;
} MinisysAsmSymbol;

typedef struct MinisysAssembler {
    uint32_t text_base;
    uint32_t data_base;
    bool text_base_explicit;
    bool data_base_explicit;
    bool enable_rvc;      /* 是否默认开启 RV32C 16 位压缩编码 */
    uint8_t *text_bytes;
    size_t text_size;
    size_t text_capacity;
    uint8_t *data_bytes;
    size_t data_size;
    size_t data_capacity;
    MinisysAsmSymbol *symbols;
    size_t symbol_count;
    size_t symbol_capacity;
    size_t compressed_inst_count;
    size_t full32_inst_count;
    unsigned error_line;
    char error_message[256];
} MinisysAssembler;

void minisys_assembler_init(MinisysAssembler *assembler,
                            uint32_t text_base, uint32_t data_base);
void minisys_assembler_set_rvc(MinisysAssembler *assembler, bool enable_rvc);
void minisys_assembler_destroy(MinisysAssembler *assembler);

bool minisys_assemble_string(MinisysAssembler *assembler, const char *source);
const char *minisys_assembler_error(const MinisysAssembler *assembler);

bool minisys_assembler_write_binary(const MinisysAssembler *assembler, FILE *stream);
bool minisys_assembler_write_hex_dump(const MinisysAssembler *assembler, FILE *stream);
bool minisys_assembler_write_symbol_table(const MinisysAssembler *assembler, FILE *stream);
bool minisys_write_assembly_metadata(FILE *stream, const MinisysAssembler *assembler);

#endif /* MINIC_ASSEMBLER_H */
