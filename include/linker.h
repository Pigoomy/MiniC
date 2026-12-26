/**
 * Minisys-RV 链接器与存储器初始化映像（.coe / .hex / .bin）生成接口
 *
 * 将已汇编的指令段（.text）与数据段（.data）及可选运行时二进制按哈佛存储布局合并，
 * 检查 64 KiB IMEM 与 64 KiB DMEM 容量及对齐边界，并输出 Vivado Block RAM 标准 .coe、
 * Verilog $readmemh 标准 .hex 或自研 UART Loader 在线烧录 .bin 文件。
 */
#ifndef MINIC_LINKER_H
#define MINIC_LINKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define LINKER_DEFAULT_COE_DEPTH ((size_t)16384u) /* 64 KiB / 4B = 16384 x 32-bit words */

typedef struct LinkerMetadata {
    size_t text_bytes;
    size_t data_bytes;
    uint32_t text_base;
    uint32_t data_base;
    uint32_t checksum;
} LinkerMetadata;

typedef struct LinkerConfig {
    uint32_t text_base;
    uint32_t data_base;
    size_t coe_depth;
} LinkerConfig;

typedef struct LinkerResult {
    size_t user_text_words;
    size_t user_data_bytes;
    size_t runtime_text_words;
} LinkerResult;

uint8_t *linker_read_file(const char *path, size_t *size_out);
uint32_t linker_checksum(const uint8_t *data, size_t size);

bool linker_metadata_write(FILE *stream, const LinkerMetadata *metadata);
bool linker_metadata_read(FILE *stream, LinkerMetadata *metadata_out);

bool linker_write_coe_words(const char *path, const uint32_t *words, size_t word_count);
bool linker_write_hex_words(const char *path, const uint32_t *words, size_t word_count);
bool linker_write_bin_words(const char *path, const uint32_t *words, size_t word_count);

bool linker_link(const uint8_t *user_binary, size_t user_size, size_t text_bytes,
                 const uint8_t *runtime_binary, size_t runtime_size,
                 const LinkerConfig *config,
                 const char *prgmip32_path, const char *dmem32_path,
                 LinkerResult *result_out);

#endif /* MINIC_LINKER_H */
