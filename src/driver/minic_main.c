/**
 * MiniC 全功能命令行工具链入口
 *
 * 完整串联：
 *   1. 前端：Flex/Bison 词法语法、AST/DOT 导出、双命名空间静态语义与可配置 MMIO 检查；
 *   2. 中端：规范化 TTAC v0.27 降低、三模式 TV-* 验证器、五项可独立开关的机器无关局部优化；
 *   3. 后端：Minisys-RV（RV32IMC + Zicsr）目标代码生成与四项架构优化、两遍 RISC-V 汇编器
 *      （支持伪指令与 RV32C 16 位自动压缩）、哈佛链接器及 .coe / .bin 双模映像生成。
 */
#include "parser.h"
#include "ast_print.h"
#include "ast_dot.h"
#include "type_check.h"
#include "symbol_print.h"
#include "type_print.h"
#include "ttac_lower.h"
#include "ttac_validate.h"
#include "ttac_opt.h"
#include "minisys_codegen.h"
#include "minisys_image.h"
#include "assembler.h"
#include "linker.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

typedef enum OutputMode {
    OUTPUT_NONE = 0,
    OUTPUT_AST,
    OUTPUT_DOT,
    OUTPUT_SYMBOLS,
    OUTPUT_BINDINGS,
    OUTPUT_TYPES,
    OUTPUT_FLOW,
    OUTPUT_TTAC,
    OUTPUT_MACHINE,
    OUTPUT_ASM,
    OUTPUT_SYSTEM_ASM,
    OUTPUT_COE,
    OUTPUT_BIN
} OutputMode;

static void print_usage(const char *program)
{
    printf("usage: %s [--check-syntax | --check-semantics] "
           "[--dump-ast | --dump-ast-dot | --dump-symbols | --dump-bindings | "
           "--dump-types | --dump-flow | --dump-ttac | --dump-machine] "
           "[--emit-asm --data-base=ADDR | --emit-system-asm [--data-base=ADDR] | "
           "--emit-coe [--data-base=ADDR] [--prgmip32=FILE] [--dmem32=FILE] | "
           "--emit-bin --imem-bin=FILE [--dmem-bin=FILE] [--data-base=ADDR]] "
           "[--opt | -O1 | -O0 | --opt=LIST] [--backend-opt=BLIST] [--rvc | --no-rvc] [--opt-stats] "
           "[--ports=FILE] [source.mc | -]\n"
           "   or: %s --assemble [--text-base=ADDR] [--data-base=ADDR] [--rvc | --no-rvc] "
           "[--metadata=FILE] [--output=FILE | --hex-dump | --dump-asm-symbols] [input.s | -]\n"
           "   or: %s --link (--metadata=FILE | --text-bytes=N --text-base=ADDR --data-base=ADDR) "
           "[--runtime=FILE] [--prgmip32=FILE] [--dmem32=FILE] input.bin\n"
           "TTAC optimizations (LIST): all, none, mem-forward, const-fold, copy-prop, cse, dce.\n"
           "RV32 backend opts (BLIST): all, none, reg-alloc, imm-fold, leaf-frame, sched, rvc.\n",
           program, program, program);
}

static bool parse_u32_address(const char *text, uint32_t *value_out)
{
    unsigned long long value;
    char *end = NULL;
    int base = 10;

    if (text == NULL || value_out == NULL || text[0] == '\0' ||
        text[0] == '-' || text[0] == '+')
        return false;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        if (text[2] == '\0') return false;
        base = 16;
    }
    errno = 0;
    value = strtoull(text, &end, base);
    if (errno == ERANGE || end == text || end == NULL || *end != '\0' || value > UINT32_MAX)
        return false;
    *value_out = (uint32_t)value;
    return true;
}

/* 支持从普通文件或管道/标准输入完整读取文本 */
static char *read_entire_stream_text(FILE *stream, size_t *len_out)
{
    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (buf == NULL) return NULL;
    for (;;) {
        size_t n;
        if (len + 2048 > cap) {
            size_t next = cap * 2;
            char *grown = realloc(buf, next);
            if (grown == NULL) { free(buf); return NULL; }
            buf = grown;
            cap = next;
        }
        n = fread(buf + len, 1, cap - len - 1, stream);
        len += n;
        if (n == 0) {
            if (ferror(stream)) { free(buf); return NULL; }
            break;
        }
    }
    buf[len] = '\0';
    if (len_out != NULL) *len_out = len;
    return buf;
}

static void print_ttac_internal_error(const TtacValidationResult *validation)
{
    fprintf(stderr, "internal TTAC validation failure [%s]",
            ttac_validation_code_text(validation->code));
    if (validation->function_name != NULL)
        fprintf(stderr, " in @%s", validation->function_name);
    if (validation->block_label != NULL)
        fprintf(stderr, " (%s)", validation->block_label);
    if (validation->subject_name != NULL)
        fprintf(stderr, " on '%s'", validation->subject_name);
    if (validation->message != NULL)
        fprintf(stderr, ": %s", validation->message);
    fputc('\n', stderr);
}

typedef struct CompilePipelineConfig {
    OutputMode mode;
    bool full_check;
    bool run_ttac;
    unsigned ttac_opt_flags;
    unsigned backend_opt_flags;
    bool print_opt_stats;
    uint32_t data_base_address;
    const char *prgm_coe_path;
    const char *data_coe_path;
    const char *imem_bin_path;
    const char *dmem_bin_path;
} CompilePipelineConfig;

static int run_compile_pipeline(const AstContext *ast, const PortCatalog *ports,
                                const CompilePipelineConfig *cfg)
{
    NameResolutionContext names;
    StaticAnalysisContext analysis;
    TtacContext ttac;
    bool analysis_ready = false;
    bool ttac_ready = false;
    bool success;
    int result = 1;

    name_resolution_context_init(&names, 0);
    success = name_resolution_run(&names, ast, ports);
    if (names.failed) { result = 2; goto cleanup; }

    if (cfg->full_check) {
        if (!static_analysis_context_init(&analysis, ast, &names, ports, PROFILE_STANDARD, 0)) {
            static_analysis_context_destroy(&analysis);
            result = 2;
            goto cleanup;
        }
        analysis_ready = true;
        success = static_analysis_run(&analysis) && success;
        if (analysis.failed) { result = 2; goto cleanup; }
    }

    if (!success) {
        bool printed = name_diagnostics_print(stderr, ast, &names);
        if (analysis_ready && !static_diagnostics_print(stderr, ast, &analysis)) printed = false;
        result = printed ? 1 : 2;
        goto cleanup;
    }

    if (cfg->run_ttac) {
        TtacValidationResult validation;
        TtacOptStats stats;
        MinisysMemoryMap map = minisys_memory_map_default();
        map.data_base = cfg->data_base_address;
        memset(&stats, 0, sizeof(stats));

        if (!ttac_context_init(&ttac, ast, &names, &analysis, 0)) {
            result = 2;
            goto cleanup;
        }
        ttac_ready = true;
        if (!ttac_lower_translation_unit(&ttac, "minic")) {
            fputs("internal error: TTAC lowering failed\n", stderr);
            result = 2;
            goto cleanup;
        }
        if (!ttac_module_validate(&ttac, &validation)) {
            print_ttac_internal_error(&validation);
            result = 2;
            goto cleanup;
        }
        if (cfg->ttac_opt_flags != TTAC_OPT_NONE) {
            if (!ttac_optimize_module(&ttac, cfg->ttac_opt_flags, &stats)) {
                if (!ttac_module_validate(&ttac, &validation)) {
                    print_ttac_internal_error(&validation);
                } else {
                    fputs("internal error: TTAC optimization failed\n", stderr);
                }
                result = 2;
                goto cleanup;
            }
        }
        if (cfg->print_opt_stats && !ttac_opt_stats_print(stdout, &stats)) {
            result = 2;
            goto cleanup;
        }

        switch (cfg->mode) {
        case OUTPUT_NONE:
            result = 0;
            break;
        case OUTPUT_TTAC:
            result = ttac_module_print(stdout, ttac.module) ? 0 : 2;
            break;
        case OUTPUT_MACHINE: {
            MinisysCodegenStats bstats;
            if (!minisys_codegen_print_structured_ex(
                    stdout, ttac.module, cfg->backend_opt_flags, &bstats)) {
                result = 2;
            } else if (cfg->print_opt_stats && !minisys_codegen_stats_print(stdout, &bstats)) {
                result = 2;
            } else {
                result = 0;
            }
            break;
        }
        case OUTPUT_ASM: {
            MinisysCodegenStats bstats;
            if (!minisys_codegen_print_assembly_ex(stdout, ttac.module,
                                                   cfg->data_base_address,
                                                   cfg->backend_opt_flags, &bstats)) {
                fputs("Minisys assembly emission failed: invalid data base or "
                      "unresolved external function symbol\n", stderr);
                result = 1;
            } else if (cfg->print_opt_stats && !minisys_codegen_stats_print(stdout, &bstats)) {
                result = 2;
            } else {
                result = 0;
            }
            break;
        }
        case OUTPUT_SYSTEM_ASM: {
            MinisysCodegenStats bstats;
            if (!minisys_codegen_print_system_assembly_ex(stdout, ttac.module,
                                                          &map, cfg->backend_opt_flags, &bstats)) {
                fputs("Minisys system assembly emission failed: invalid RAM layout or "
                      "unresolved external function symbol\n", stderr);
                result = 1;
            } else if (cfg->print_opt_stats && !minisys_codegen_stats_print(stdout, &bstats)) {
                result = 2;
            } else {
                result = 0;
            }
            break;
        }
        case OUTPUT_COE: {
            MinisysCodegenStats bstats;
            if (!minisys_emit_image_with_stats(ttac.module, &map, cfg->backend_opt_flags,
                                               cfg->prgm_coe_path, cfg->data_coe_path,
                                               cfg->imem_bin_path, cfg->dmem_bin_path,
                                               &bstats)) {
                fputs("Minisys system image generation failed: invalid RAM layout, "
                      "unresolved symbol, assembly failure or I/O error\n", stderr);
                result = 1;
            } else if (cfg->print_opt_stats && !minisys_codegen_stats_print(stdout, &bstats)) {
                result = 2;
            } else {
                result = 0;
            }
            break;
        }
        case OUTPUT_BIN: {
            MinisysCodegenStats bstats;
            if (!minisys_emit_image_with_stats(ttac.module, &map, cfg->backend_opt_flags,
                                               NULL, NULL, cfg->imem_bin_path, cfg->dmem_bin_path,
                                               &bstats)) {
                fputs("Minisys binary image generation failed\n", stderr);
                result = 1;
            } else if (cfg->print_opt_stats && !minisys_codegen_stats_print(stdout, &bstats)) {
                result = 2;
            } else {
                result = 0;
            }
            break;
        }
        default:
            result = 2;
            break;
        }
        goto cleanup;
    }

    switch (cfg->mode) {
    case OUTPUT_SYMBOLS: success = symbol_print(stdout, ast, &names); break;
    case OUTPUT_BINDINGS: success = binding_print(stdout, ast == names.ast ? &names : &names); break;
    case OUTPUT_TYPES: success = type_annotations_print(stdout, &analysis); break;
    case OUTPUT_FLOW: success = flow_summaries_print(stdout, &analysis); break;
    default: break;
    }
    result = success ? 0 : 2;

cleanup:
    if (result == 2 && !ttac_ready) {
        fputs("failed to allocate or write semantic analysis resources\n", stderr);
    }
    if (ttac_ready) ttac_context_destroy(&ttac);
    if (analysis_ready) static_analysis_context_destroy(&analysis);
    name_resolution_context_destroy(&names);
    return result;
}

static int run_assemble_cli(FILE *input, const char *source_name,
                            uint32_t text_base, uint32_t data_base,
                            bool data_base_set, bool enable_rvc,
                            const char *metadata_file, const char *output_file,
                            bool hex_dump, bool dump_symbols)
{
    char *asm_source = read_entire_stream_text(input, NULL);
    MinisysAssembler asm_ctx;
    int rc = 0;

    if (asm_source == NULL) {
        fputs("failed to read assembly input\n", stderr);
        return 2;
    }

    minisys_assembler_init(&asm_ctx, text_base, data_base);
    minisys_assembler_set_rvc(&asm_ctx, enable_rvc);
    if (!minisys_assemble_string(&asm_ctx, asm_source)) {
        fprintf(stderr, "%s:%u:1: assembly error: %s\n",
                source_name, asm_ctx.error_line, minisys_assembler_error(&asm_ctx));
        free(asm_source);
        minisys_assembler_destroy(&asm_ctx);
        return 1;
    }
    free(asm_source);

    if (data_base_set && asm_ctx.data_base_explicit && asm_ctx.data_base != data_base) {
        fprintf(stderr, "%s:1:1: assembly error: .data and --data-base disagree\n", source_name);
        minisys_assembler_destroy(&asm_ctx);
        return 2;
    }

    if (metadata_file != NULL) {
        FILE *meta_fp = fopen(metadata_file, "wb");
        bool ok = meta_fp != NULL && minisys_write_assembly_metadata(meta_fp, &asm_ctx);
        if (meta_fp != NULL && fclose(meta_fp) != 0) ok = false;
        if (!ok) {
            fputs("failed to write assembly metadata\n", stderr);
            minisys_assembler_destroy(&asm_ctx);
            return 2;
        }
    }

    if (hex_dump) {
        if (!minisys_assembler_write_hex_dump(&asm_ctx, stdout)) rc = 2;
    } else if (dump_symbols) {
        if (!minisys_assembler_write_symbol_table(&asm_ctx, stdout)) rc = 2;
    } else {
        FILE *out = stdout;
        if (output_file != NULL) {
            out = fopen(output_file, "wb");
            if (out == NULL) {
                perror(output_file);
                minisys_assembler_destroy(&asm_ctx);
                return 2;
            }
        }
        if (!minisys_assembler_write_binary(&asm_ctx, out)) rc = 2;
        if (output_file != NULL && fclose(out) != 0) rc = 2;
    }

    minisys_assembler_destroy(&asm_ctx);
    return rc;
}

static int run_link_cli(const char *binary_path, const char *metadata_file,
                        bool text_bytes_set, size_t text_bytes,
                        bool text_base_set, uint32_t text_base,
                        bool data_base_set, uint32_t data_base,
                        const char *runtime_file,
                        const char *prgmip32_file, const char *dmem32_file)
{
    size_t user_size = 0;
    uint8_t *user_binary;
    size_t runtime_size = 0;
    uint8_t *runtime_binary = NULL;
    LinkerConfig config;
    LinkerResult link_res;

    if (binary_path == NULL || strcmp(binary_path, "-") == 0) {
        fputs("--link requires an input binary file path\n", stderr);
        return 2;
    }
    user_binary = linker_read_file(binary_path, &user_size);
    if (user_binary == NULL) {
        fprintf(stderr, "failed to read user binary: %s\n", binary_path);
        return 2;
    }

    if (metadata_file != NULL) {
        LinkerMetadata m;
        FILE *mfp = fopen(metadata_file, "rb");
        bool valid = mfp != NULL && linker_metadata_read(mfp, &m);
        if (mfp != NULL) fclose(mfp);
        if (!valid || m.text_bytes + m.data_bytes != user_size ||
            m.checksum != linker_checksum(user_binary, user_size) ||
            (text_bytes_set && text_bytes != m.text_bytes) ||
            (text_base_set && text_base != m.text_base) ||
            (data_base_set && data_base != m.data_base)) {
            fprintf(stderr, "%s:1:1: link error: inconsistent image metadata\n", binary_path);
            free(user_binary);
            return 2;
        }
        text_bytes = m.text_bytes;
        text_base  = m.text_base;
        data_base  = m.data_base;
    }

    if (text_bytes > user_size) {
        fprintf(stderr, "--text-bytes=%zu exceeds file size %zu\n", text_bytes, user_size);
        free(user_binary);
        return 2;
    }

    if (runtime_file != NULL) {
        runtime_binary = linker_read_file(runtime_file, &runtime_size);
        if (runtime_binary == NULL) {
            fprintf(stderr, "failed to read runtime binary: %s\n", runtime_file);
            free(user_binary);
            return 2;
        }
    }

    config.text_base = text_base;
    config.data_base = data_base;
    config.coe_depth = LINKER_DEFAULT_COE_DEPTH;

    if (!linker_link(user_binary, user_size, text_bytes,
                     runtime_binary, runtime_size, &config,
                     prgmip32_file, dmem32_file, &link_res)) {
        fputs("link failed: section overlap, capacity overflow or output error\n", stderr);
        free(user_binary);
        free(runtime_binary);
        return 1;
    }

    free(user_binary);
    free(runtime_binary);
    return 0;
}

int main(int argc, char **argv)
{
    static const struct { const char *flag; OutputMode mode; } mode_table[] = {
        {"--dump-ast",        OUTPUT_AST},
        {"--dump-ast-dot",    OUTPUT_DOT},
        {"--dump-symbols",    OUTPUT_SYMBOLS},
        {"--dump-bindings",   OUTPUT_BINDINGS},
        {"--dump-types",      OUTPUT_TYPES},
        {"--dump-flow",       OUTPUT_FLOW},
        {"--dump-ttac",       OUTPUT_TTAC},
        {"--dump-machine",    OUTPUT_MACHINE},
        {"--emit-asm",        OUTPUT_ASM},
        {"--emit-system-asm", OUTPUT_SYSTEM_ASM},
        {"--emit-coe",        OUTPUT_COE},
        {"--emit-bin",        OUTPUT_BIN}
    };

    AstContext context;
    PortCatalog ports;
    FILE *input = stdin;
    const char *path = NULL;
    const char *ports_path = NULL;
    OutputMode mode = OUTPUT_NONE;
    int explicit_check = 0; /* 0 自动，1 仅语法，2 完整语义 */
    bool assemble_mode = false;
    bool link_mode = false;
    bool hex_dump = false;
    bool dump_asm_symbols = false;
    const char *metadata_file = NULL;
    const char *output_file = NULL;
    const char *runtime_file = NULL;
    const char *prgmip32_file = "prgmip32.coe";
    const char *dmem32_file = "dmem32.coe";
    const char *imem_bin_file = NULL;
    const char *dmem_bin_file = NULL;
    bool data_base_set = false;
    uint32_t data_base_address = MINISYS_DATA_BASE;
    bool text_base_set = false;
    uint32_t text_base_address = MINISYS_TEXT_BASE;
    bool text_bytes_set = false;
    size_t text_bytes = 0;
    bool opt_specified = false;
    bool backend_opt_specified = false;
    bool rvc_override_set = false;
    bool rvc_override_val = false;
    bool print_opt_stats = false;
    unsigned ttac_opt_flags = TTAC_OPT_NONE;
    unsigned backend_opt_flags = MINISYS_BOPT_NONE;
    int result = 2;
    int argument;

    for (argument = 1; argument < argc; argument++) {
        const char *option = argv[argument];
        size_t m_idx;

        if (strcmp(option, "--help") == 0) { print_usage(argv[0]); return 0; }
        if (strcmp(option, "--check-syntax") == 0 || strcmp(option, "--check-semantics") == 0) {
            int selected = strcmp(option, "--check-syntax") == 0 ? 1 : 2;
            if (explicit_check != 0 && explicit_check != selected) {
                fputs("choose exactly one checking mode\n", stderr); return 2;
            }
            explicit_check = selected;
            continue;
        }
        if (strncmp(option, "--ports=", 8) == 0) {
            if (ports_path != NULL || option[8] == '\0') {
                fputs("invalid or repeated --ports option\n", stderr); return 2;
            }
            ports_path = option + 8;
            continue;
        }
        if (strcmp(option, "--opt") == 0 || strcmp(option, "-O1") == 0) {
            opt_specified = true;
            ttac_opt_flags = TTAC_OPT_ALL;
            if (!backend_opt_specified) backend_opt_flags = MINISYS_BOPT_ALL;
            continue;
        }
        if (strcmp(option, "-O0") == 0) {
            opt_specified = true;
            ttac_opt_flags = TTAC_OPT_NONE;
            if (!backend_opt_specified) backend_opt_flags = MINISYS_BOPT_NONE;
            continue;
        }
        if (strncmp(option, "--opt=", 6) == 0) {
            unsigned parsed = 0;
            if (!ttac_parse_opt_flags(option + 6, &parsed)) {
                fprintf(stderr, "invalid --opt specification: %s\n", option + 6);
                return 2;
            }
            opt_specified = true;
            ttac_opt_flags = parsed;
            continue;
        }
        if (strncmp(option, "--backend-opt=", 14) == 0) {
            unsigned parsed = 0;
            if (!minisys_parse_backend_opt_flags(option + 14, &parsed)) {
                fprintf(stderr, "invalid --backend-opt specification: %s\n", option + 14);
                return 2;
            }
            backend_opt_specified = true;
            backend_opt_flags = parsed;
            continue;
        }
        if (strcmp(option, "--rvc") == 0) {
            rvc_override_set = true;
            rvc_override_val = true;
            continue;
        }
        if (strcmp(option, "--no-rvc") == 0) {
            rvc_override_set = true;
            rvc_override_val = false;
            continue;
        }
        if (strcmp(option, "--opt-stats") == 0) {
            print_opt_stats = true;
            continue;
        }
        if (strcmp(option, "--assemble") == 0) { assemble_mode = true; continue; }
        if (strcmp(option, "--link") == 0) { link_mode = true; continue; }
        if (strcmp(option, "--hex-dump") == 0) { hex_dump = true; continue; }
        if (strcmp(option, "--dump-asm-symbols") == 0) { dump_asm_symbols = true; continue; }
        if (strncmp(option, "--metadata=", 11) == 0) {
            if (option[11] == '\0') return 2;
            metadata_file = option + 11;
            continue;
        }
        if (strncmp(option, "--output=", 9) == 0) {
            if (option[9] == '\0') return 2;
            output_file = option + 9;
            continue;
        }
        if (strncmp(option, "--runtime=", 10) == 0) {
            if (option[10] == '\0') return 2;
            runtime_file = option + 10;
            continue;
        }
        if (strncmp(option, "--prgmip32=", 11) == 0) {
            if (option[11] == '\0') return 2;
            prgmip32_file = option + 11;
            continue;
        }
        if (strncmp(option, "--dmem32=", 9) == 0) {
            if (option[9] == '\0') return 2;
            dmem32_file = option + 9;
            continue;
        }
        if (strncmp(option, "--imem-bin=", 11) == 0) {
            if (option[11] == '\0') return 2;
            imem_bin_file = option + 11;
            continue;
        }
        if (strncmp(option, "--dmem-bin=", 11) == 0) {
            if (option[11] == '\0') return 2;
            dmem_bin_file = option + 11;
            continue;
        }
        if (strncmp(option, "--data-base=", 12) == 0) {
            if (data_base_set || !parse_u32_address(option + 12, &data_base_address)) {
                fprintf(stderr, "invalid or repeated --data-base: %s\n", option + 12);
                return 2;
            }
            data_base_set = true;
            continue;
        }
        if (strncmp(option, "--text-base=", 12) == 0) {
            if (text_base_set || !parse_u32_address(option + 12, &text_base_address)) {
                fprintf(stderr, "invalid or repeated --text-base: %s\n", option + 12);
                return 2;
            }
            text_base_set = true;
            continue;
        }
        if (strncmp(option, "--text-bytes=", 13) == 0) {
            char *endp = NULL;
            unsigned long v = strtoul(option + 13, &endp, 0);
            if (text_bytes_set || option[13] == '\0' || *endp != '\0' || v == 0 || (v % 4ul) != 0) {
                fprintf(stderr, "invalid --text-bytes: %s\n", option + 13);
                return 2;
            }
            text_bytes = (size_t)v;
            text_bytes_set = true;
            continue;
        }
        if (strcmp(option, "--profile=basic") == 0 ||
            strcmp(option, "--profile=standard") == 0 ||
            strcmp(option, "--profile=advanced") == 0) {
            continue;
        }

        for (m_idx = 0; m_idx < sizeof(mode_table) / sizeof(mode_table[0]); m_idx++) {
            if (strcmp(option, mode_table[m_idx].flag) == 0) break;
        }
        if (m_idx < sizeof(mode_table) / sizeof(mode_table[0])) {
            if (mode != OUTPUT_NONE) {
                fputs("choose exactly one output/dump option\n", stderr);
                return 2;
            }
            mode = mode_table[m_idx].mode;
        } else if (option[0] == '-' && strcmp(option, "-") != 0) {
            fprintf(stderr, "unknown option: %s\n", option);
            return 2;
        } else if (path != NULL) {
            fputs("only one input file is supported\n", stderr);
            return 2;
        } else {
            path = option;
        }
    }

    if (rvc_override_set) {
        if (rvc_override_val) backend_opt_flags |= MINISYS_BOPT_RVC;
        else backend_opt_flags &= ~MINISYS_BOPT_RVC;
    }

    /* 命令行组合合法性校验 */
    if (assemble_mode && link_mode) {
        fputs("--assemble and --link are mutually exclusive\n", stderr);
        return 2;
    }
    if ((assemble_mode || link_mode) &&
        (mode != OUTPUT_NONE || explicit_check != 0 || ports_path != NULL ||
         opt_specified || print_opt_stats)) {
        fputs("--assemble/--link cannot be combined with C frontend/TTAC options\n", stderr);
        return 2;
    }
    if ((hex_dump || dump_asm_symbols) && !assemble_mode) {
        fputs("--hex-dump and --dump-asm-symbols require --assemble\n", stderr);
        return 2;
    }
    if (hex_dump && dump_asm_symbols) {
        fputs("--hex-dump and --dump-asm-symbols are mutually exclusive\n", stderr);
        return 2;
    }
    if ((hex_dump || dump_asm_symbols) && output_file != NULL) {
        fputs("--hex-dump/--dump-asm-symbols cannot be combined with --output\n", stderr);
        return 2;
    }
    if (output_file != NULL && !assemble_mode) {
        fputs("--output is only valid with --assemble\n", stderr);
        return 2;
    }
    if (metadata_file != NULL && !assemble_mode && !link_mode) {
        fputs("--metadata requires --assemble or --link\n", stderr);
        return 2;
    }
    if (text_base_set && !assemble_mode && !link_mode) {
        fputs("--text-base requires --assemble or --link\n", stderr);
        return 2;
    }
    if (text_bytes_set && !link_mode) {
        fputs("--text-bytes requires --link\n", stderr);
        return 2;
    }
    if (runtime_file != NULL && !link_mode) {
        fputs("--runtime requires --link\n", stderr);
        return 2;
    }

    /* 1. --link 独立模式 */
    if (link_mode) {
        if (metadata_file == NULL && (!text_bytes_set || !text_base_set || !data_base_set)) {
            fputs("--link requires --metadata=FILE or explicit --text-bytes, --text-base and --data-base\n",
                  stderr);
            return 2;
        }
        if (strcmp(prgmip32_file, dmem32_file) == 0 ||
            (path != NULL && (strcmp(prgmip32_file, path) == 0 || strcmp(dmem32_file, path) == 0))) {
            fputs("input and output artifact paths must be distinct\n", stderr);
            return 2;
        }
        return run_link_cli(path, metadata_file, text_bytes_set, text_bytes,
                            text_base_set, text_base_address,
                            data_base_set, data_base_address,
                            runtime_file, prgmip32_file, dmem32_file);
    }

    /* 2. --assemble 独立模式 */
    if (assemble_mode) {
        bool use_rvc = rvc_override_set ? rvc_override_val
                                        : ((backend_opt_flags & MINISYS_BOPT_RVC) != 0);
        int rc;
        if (path != NULL && output_file != NULL && strcmp(path, output_file) == 0) {
            fputs("input and output artifact paths must be distinct\n", stderr);
            return 2;
        }
        if (path != NULL && strcmp(path, "-") != 0) {
            input = fopen(path, "rb");
            if (input == NULL) { perror(path); return 2; }
        }
        rc = run_assemble_cli(input, input == stdin ? "<stdin>" : path,
                              text_base_address, data_base_address, data_base_set,
                              use_rvc, metadata_file, output_file,
                              hex_dump, dump_asm_symbols);
        if (input != stdin && fclose(input) != 0) rc = 2;
        if (fflush(stdout) != 0) rc = 2;
        return rc;
    }

    /* 3. C 源程序编译流水线校验 */
    if (mode == OUTPUT_ASM && !data_base_set) {
        fputs("--emit-asm requires --data-base=ADDR\n", stderr);
        return 2;
    }
    if (mode == OUTPUT_BIN && imem_bin_file == NULL) {
        fputs("--emit-bin requires --imem-bin=FILE\n", stderr);
        return 2;
    }
    if (data_base_set && mode != OUTPUT_ASM && mode != OUTPUT_SYSTEM_ASM &&
        mode != OUTPUT_COE && mode != OUTPUT_BIN) {
        fputs("--data-base requires --emit-asm, --emit-system-asm, --emit-coe or --emit-bin\n", stderr);
        return 2;
    }
    if (explicit_check == 1 &&
        (mode >= OUTPUT_SYMBOLS || opt_specified || backend_opt_specified ||
         rvc_override_set || print_opt_stats)) {
        fputs("semantic/TTAC/backend options cannot be combined with --check-syntax\n", stderr);
        return 2;
    }
    if ((opt_specified || backend_opt_specified || rvc_override_set || print_opt_stats) &&
        mode != OUTPUT_NONE && mode < OUTPUT_TTAC) {
        fputs("optimization options require TTAC/backend output or default check mode\n", stderr);
        return 2;
    }
    if (mode == OUTPUT_COE && strcmp(prgmip32_file, dmem32_file) == 0) {
        fputs("prgmip32 and dmem32 output paths must be distinct\n", stderr);
        return 2;
    }

    if (path != NULL && strcmp(path, "-") != 0) {
        input = fopen(path, "rb");
        if (input == NULL) { perror(path); return 2; }
    }

    ast_context_init(&context, 0);
    port_catalog_init_minisys_rv(&ports);
    switch (minic_parse_stream(&context, input, input == stdin ? "<stdin>" : path)) {
    case MINIC_PARSE_OK: {
        bool run_ttac = (mode >= OUTPUT_TTAC || opt_specified ||
                         backend_opt_specified || print_opt_stats);
        bool full_check = explicit_check == 2 || mode == OUTPUT_TYPES ||
            mode == OUTPUT_FLOW || run_ttac ||
            (mode == OUTPUT_NONE && explicit_check != 1);
        bool check_names = full_check || mode == OUTPUT_SYMBOLS || mode == OUTPUT_BINDINGS;

        result = 0;
        if (check_names && ports_path != NULL) {
            FILE *catalog = fopen(ports_path, "rb");
            if (catalog == NULL) { perror(ports_path); result = 2; break; }
            if (!port_catalog_load(&ports, catalog, stderr)) result = 2;
            if (fclose(catalog) != 0) result = 2;
            if (result != 0) break;
        }
        if (check_names) {
            CompilePipelineConfig cfg;
            cfg.mode = mode;
            cfg.full_check = full_check;
            cfg.run_ttac = run_ttac;
            cfg.ttac_opt_flags = ttac_opt_flags;
            cfg.backend_opt_flags = backend_opt_flags;
            cfg.print_opt_stats = print_opt_stats;
            cfg.data_base_address = data_base_address;
            cfg.prgm_coe_path = prgmip32_file;
            cfg.data_coe_path = dmem32_file;
            cfg.imem_bin_path = imem_bin_file;
            cfg.dmem_bin_path = dmem_bin_file;
            result = run_compile_pipeline(&context, &ports, &cfg);
        }
        if (result == 0 && mode == OUTPUT_AST) result = ast_print(stdout, &context, context.root) ? 0 : 2;
        if (result == 0 && mode == OUTPUT_DOT) result = ast_dot_print(stdout, &context, context.root) ? 0 : 2;
        if (fflush(stdout) != 0) result = 2;
        break;
    }
    case MINIC_PARSE_RESOURCE_ERROR:
        fputs("failed to allocate parser/AST resources\n", stderr); result = 2; break;
    case MINIC_PARSE_ERROR: result = 1; break;
    }

    if (input != stdin && fclose(input) != 0) result = 2;
    port_catalog_destroy(&ports);
    ast_context_destroy(&context);
    return result;
}
