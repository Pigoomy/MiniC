/**
 * Minisys-RV 一站式系统映像生成接口（TTAC 模块 -> 系统汇编 -> 汇编 -> 链接 -> COE/HEX/BIN）
 */
#ifndef MINIC_MINISYS_IMAGE_H
#define MINIC_MINISYS_IMAGE_H

#include "minisys_codegen.h"

bool minisys_emit_image_with_stats(const TtacModule *module, const MinisysMemoryMap *map,
                                   unsigned backend_opt_flags,
                                   const char *prgm_coe_path, const char *data_coe_path,
                                   const char *imem_bin_path, const char *dmem_bin_path,
                                   MinisysCodegenStats *stats_out);

bool minisys_emit_image_ex(const TtacModule *module, const MinisysMemoryMap *map,
                           unsigned backend_opt_flags,
                           const char *prgm_coe_path, const char *data_coe_path,
                           const char *imem_bin_path, const char *dmem_bin_path);

bool minisys_emit_image(const TtacModule *module, const MinisysMemoryMap *map,
                        const char *prgm_coe_path, const char *data_coe_path);

#endif /* MINIC_MINISYS_IMAGE_H */
