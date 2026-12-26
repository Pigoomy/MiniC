/**
 * Minisys-RV 链接器与存储器初始化映像（.coe / .hex / .bin）生成实现
 */
#include "linker.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

uint8_t *linker_read_file(const char *path, size_t *size_out)
{
    FILE *fp;
    long len;
    uint8_t *buf;

    if (path == NULL || size_out == NULL) return NULL;
    fp = fopen(path, "rb");
    if (fp == NULL) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0 || (len = ftell(fp)) < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    buf = malloc((size_t)len + 1);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    if (len > 0 && fread(buf, 1, (size_t)len, fp) != (size_t)len) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[len] = 0;
    fclose(fp);
    *size_out = (size_t)len;
    return buf;
}

uint32_t linker_checksum(const uint8_t *data, size_t size)
{
    uint32_t csum = UINT32_C(2166136261);
    size_t i;
    for (i = 0; i < size; i++) {
        csum ^= data[i];
        csum *= UINT32_C(16777619);
    }
    return csum;
}

bool linker_metadata_write(FILE *stream, const LinkerMetadata *metadata)
{
    if (stream == NULL || metadata == NULL) return false;
    return fprintf(stream,
                   "MINISYS_RV_META_V1\n"
                   "text_bytes=%zu\n"
                   "data_bytes=%zu\n"
                   "text_base=0x%08" PRIX32 "\n"
                   "data_base=0x%08" PRIX32 "\n"
                   "checksum=0x%08" PRIX32 "\n",
                   metadata->text_bytes,
                   metadata->data_bytes,
                   metadata->text_base,
                   metadata->data_base,
                   metadata->checksum) >= 0;
}

bool linker_metadata_read(FILE *stream, LinkerMetadata *metadata_out)
{
    unsigned long long tb = 0, db = 0;
    unsigned int tbase = 0, dbase = 0, csum = 0;
    char header[64];

    if (stream == NULL || metadata_out == NULL) return false;
    if (fscanf(stream, "%63s", header) != 1 ||
        strcmp(header, "MINISYS_RV_META_V1") != 0)
        return false;
    if (fscanf(stream,
               " text_bytes=%llu"
               " data_bytes=%llu"
               " text_base=0x%x"
               " data_base=0x%x"
               " checksum=0x%x",
               &tb, &db, &tbase, &dbase, &csum) != 5)
        return false;

    metadata_out->text_bytes = (size_t)tb;
    metadata_out->data_bytes = (size_t)db;
    metadata_out->text_base  = (uint32_t)tbase;
    metadata_out->data_base  = (uint32_t)dbase;
    metadata_out->checksum   = (uint32_t)csum;
    return true;
}

bool linker_write_coe_words(const char *path, const uint32_t *words, size_t word_count)
{
    FILE *fp;
    size_t i;
    if (path == NULL || words == NULL || word_count == 0) return false;
    fp = fopen(path, "wb");
    if (fp == NULL) return false;

    if (fputs("memory_initialization_radix=16;\n"
              "memory_initialization_vector=\n", fp) < 0) {
        fclose(fp);
        return false;
    }
    for (i = 0; i < word_count; i++) {
        char sep = (i + 1 == word_count) ? ';' : ',';
        if (fprintf(fp, "%08" PRIx32 "%c\n", words[i], sep) < 0) {
            fclose(fp);
            return false;
        }
    }
    return fclose(fp) == 0;
}

bool linker_write_hex_words(const char *path, const uint32_t *words, size_t word_count)
{
    FILE *fp;
    size_t i;
    if (path == NULL || words == NULL || word_count == 0) return false;
    fp = fopen(path, "wb");
    if (fp == NULL) return false;
    for (i = 0; i < word_count; i++) {
        if (fprintf(fp, "%08" PRIx32 "\n", words[i]) < 0) {
            fclose(fp);
            return false;
        }
    }
    return fclose(fp) == 0;
}

bool linker_write_bin_words(const char *path, const uint32_t *words, size_t word_count)
{
    FILE *fp;
    size_t i;
    if (path == NULL || words == NULL) return false;
    fp = fopen(path, "wb");
    if (fp == NULL) return false;
    for (i = 0; i < word_count; i++) {
        uint8_t le[4];
        le[0] = (uint8_t)(words[i] & 0xFFu);
        le[1] = (uint8_t)((words[i] >> 8) & 0xFFu);
        le[2] = (uint8_t)((words[i] >> 16) & 0xFFu);
        le[3] = (uint8_t)((words[i] >> 24) & 0xFFu);
        if (fwrite(le, 1, 4, fp) != 4) {
            fclose(fp);
            return false;
        }
    }
    return fclose(fp) == 0;
}

static uint32_t unpack_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

bool linker_link(const uint8_t *user_binary, size_t user_size, size_t text_bytes,
                 const uint8_t *runtime_binary, size_t runtime_size,
                 const LinkerConfig *config,
                 const char *prgmip32_path, const char *dmem32_path,
                 LinkerResult *result_out)
{
    size_t depth;
    size_t user_text_words;
    size_t runtime_words;
    size_t data_bytes;
    size_t text_start_word;
    uint32_t *imem = NULL;
    uint32_t *dmem = NULL;
    size_t i;
    bool ok = false;

    if (user_binary == NULL || config == NULL || text_bytes > user_size ||
        (text_bytes % 4u) != 0 || (config->text_base % 4u) != 0 ||
        (config->data_base % 4u) != 0 || (runtime_size % 4u) != 0)
        return false;

    depth = config->coe_depth != 0 ? config->coe_depth : LINKER_DEFAULT_COE_DEPTH;
    user_text_words = text_bytes / 4u;
    runtime_words   = (runtime_binary != NULL) ? (runtime_size / 4u) : 0u;
    data_bytes      = user_size - text_bytes;
    text_start_word = config->text_base / 4u;

    /* 检查指令段地址冲突与 64 KiB IMEM 上界 */
    if (runtime_words > depth || text_start_word + user_text_words > depth)
        return false;
    if (runtime_words > 0 && text_start_word < runtime_words)
        return false;

    /* 检查数据段是否超出 64 KiB DMEM 上界 */
    if ((uint64_t)config->data_base + (uint64_t)data_bytes > (uint64_t)depth * 4u)
        return false;

    imem = malloc(depth * sizeof(*imem));
    dmem = calloc(depth, sizeof(*dmem));
    if (imem == NULL || dmem == NULL) goto cleanup;

    for (i = 0; i < depth; i++) imem[i] = UINT32_C(0x00000013); /* RV32I NOP */

    for (i = 0; i < runtime_words; i++) {
        imem[i] = unpack_u32_le(runtime_binary + i * 4u);
    }
    for (i = 0; i < user_text_words; i++) {
        imem[text_start_word + i] = unpack_u32_le(user_binary + i * 4u);
    }

    for (i = 0; i < data_bytes; i++) {
        size_t abs_byte = (size_t)config->data_base + i;
        size_t w_idx = abs_byte / 4u;
        unsigned shift = (unsigned)((abs_byte % 4u) * 8u);
        dmem[w_idx] |= ((uint32_t)user_binary[text_bytes + i]) << shift;
    }

    if (prgmip32_path != NULL && !linker_write_coe_words(prgmip32_path, imem, depth))
        goto cleanup;
    if (dmem32_path != NULL && !linker_write_coe_words(dmem32_path, dmem, depth))
        goto cleanup;

    if (result_out != NULL) {
        result_out->user_text_words    = user_text_words;
        result_out->user_data_bytes    = data_bytes;
        result_out->runtime_text_words = runtime_words;
    }
    ok = true;

cleanup:
    free(imem);
    free(dmem);
    return ok;
}
