/**
 * Minisys-RV 一站式系统映像生成实现（TTAC -> 系统汇编 -> 两遍汇编 -> 链接输出 COE / BIN）
 */
#include "minisys_image.h"
#include "assembler.h"
#include "linker.h"
#include <stdlib.h>
#include <string.h>

static char *read_temp_stream(FILE *stream)
{
    long len;
    char *buf;
    if (fflush(stream) != 0 || fseek(stream, 0, SEEK_END) != 0 ||
        (len = ftell(stream)) < 0 || fseek(stream, 0, SEEK_SET) != 0)
        return NULL;
    buf = malloc((size_t)len + 1);
    if (buf == NULL) return NULL;
    if (len > 0 && fread(buf, 1, (size_t)len, stream) != (size_t)len) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    return buf;
}

static bool write_trimmed_dmem_bin(const char *path, uint32_t data_base,
                                   const uint8_t *data_bytes, size_t data_size,
                                   size_t max_words)
{
    size_t total_bytes = (size_t)data_base + data_size;
    size_t word_count = (total_bytes + 3u) / 4u;
    uint32_t *words;
    size_t i;
    bool ok;

    if (word_count == 0) word_count = 1;
    if (word_count > max_words) return false;
    words = calloc(word_count, sizeof(*words));
    if (words == NULL) return false;

    for (i = 0; i < data_size; i++) {
        size_t abs_b = (size_t)data_base + i;
        words[abs_b / 4u] |= ((uint32_t)data_bytes[i]) << ((abs_b % 4u) * 8u);
    }
    while (word_count > 1 && words[word_count - 1] == 0u) word_count--;

    ok = linker_write_bin_words(path, words, word_count);
    free(words);
    return ok;
}

bool minisys_emit_image_with_stats(const TtacModule *module, const MinisysMemoryMap *map,
                                   unsigned backend_opt_flags,
                                   const char *prgm_coe_path, const char *data_coe_path,
                                   const char *imem_bin_path, const char *dmem_bin_path,
                                   MinisysCodegenStats *stats_out)
{
    MinisysMemoryMap eff_map = (map != NULL) ? *map : minisys_memory_map_default();
    FILE *asm_tmp = NULL;
    char *asm_text = NULL;
    MinisysAssembler assembler;
    uint8_t *combined = NULL;
    size_t combined_size;
    LinkerConfig lcfg;
    bool asm_inited = false;
    bool ok = false;

    if (module == NULL) return false;
    asm_tmp = tmpfile();
    if (asm_tmp == NULL) return false;

    if (!minisys_codegen_print_system_assembly_ex(asm_tmp, module, &eff_map,
                                                  backend_opt_flags, stats_out)) {
        fclose(asm_tmp);
        return false;
    }
    asm_text = read_temp_stream(asm_tmp);
    fclose(asm_tmp);
    if (asm_text == NULL) return false;

    minisys_assembler_init(&assembler, eff_map.text_base, eff_map.data_base);
    minisys_assembler_set_rvc(&assembler, (backend_opt_flags & MINISYS_BOPT_RVC) != 0);
    asm_inited = true;

    if (!minisys_assemble_string(&assembler, asm_text)) goto cleanup;
    if (assembler.text_size > eff_map.imem_bytes) goto cleanup;

    combined_size = assembler.text_size + assembler.data_size;
    combined = malloc(combined_size + 1);
    if (combined == NULL) goto cleanup;
    if (assembler.text_size > 0)
        memcpy(combined, assembler.text_bytes, assembler.text_size);
    if (assembler.data_size > 0)
        memcpy(combined + assembler.text_size, assembler.data_bytes, assembler.data_size);

    lcfg.text_base = eff_map.text_base;
    lcfg.data_base = eff_map.data_base;
    lcfg.coe_depth = eff_map.imem_bytes / 4u;

    if (!linker_link(combined, combined_size, assembler.text_size,
                     NULL, 0, &lcfg, prgm_coe_path, data_coe_path, NULL))
        goto cleanup;

    if (imem_bin_path != NULL) {
        FILE *bfp = fopen(imem_bin_path, "wb");
        if (bfp == NULL) goto cleanup;
        if (assembler.text_size > 0 &&
            fwrite(assembler.text_bytes, 1, assembler.text_size, bfp) != assembler.text_size) {
            fclose(bfp);
            goto cleanup;
        }
        if (fclose(bfp) != 0) goto cleanup;
    }

    if (dmem_bin_path != NULL) {
        if (!write_trimmed_dmem_bin(dmem_bin_path, eff_map.data_base,
                                    assembler.data_bytes, assembler.data_size,
                                    eff_map.dmem_bytes / 4u))
            goto cleanup;
    }

    ok = true;

cleanup:
    free(combined);
    if (asm_inited) minisys_assembler_destroy(&assembler);
    free(asm_text);
    return ok;
}

bool minisys_emit_image_ex(const TtacModule *module, const MinisysMemoryMap *map,
                           unsigned backend_opt_flags,
                           const char *prgm_coe_path, const char *data_coe_path,
                           const char *imem_bin_path, const char *dmem_bin_path)
{
    return minisys_emit_image_with_stats(module, map, backend_opt_flags,
                                         prgm_coe_path, data_coe_path,
                                         imem_bin_path, dmem_bin_path, NULL);
}

bool minisys_emit_image(const TtacModule *module, const MinisysMemoryMap *map,
                        const char *prgm_coe_path, const char *data_coe_path)
{
    return minisys_emit_image_ex(module, map, MINISYS_BOPT_NONE,
                                 prgm_coe_path, data_coe_path, NULL, NULL);
}
