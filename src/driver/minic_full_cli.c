/**
 * MiniC 后续完整 CLI（保留接口，暂不参与 AST 阶段构建）
 *
 * 本文件从 minic.y 原样迁出语义分析、TTAC、后端、汇编和链接驱动逻辑。
 * TTAC 和后端模块尚未实现；当前可运行入口是 src/driver/minic_main.c。
 * 本阶段不提供伪成功的后端空实现，也不丢弃原有 port_catalog_init_minisys_rv 等接口。
 */
#include "minic.tab.h"
#include "lexer.h"
#include "ast_dot.h"
#include "ast_print.h"
#include "flow_check.h"
#include "mmio_check.h"
#include "name_resolution.h"
#include "symbol_print.h"
#include "ttac_lower.h"
#include "minisys_codegen.h"
#include "minisys_image.h"
#include "assembler.h"
#include "linker.h"
#include "ttac_validate.h"
#include "type_check.h"
#include "type_print.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * SemanticCliOptions：把 main() 解析出的命令行选项打包传递。
 *
 * 编译流水线按以下顺序执行（每个阶段只在对应选项开启时运行）：
 *   词法/语法分析 → 名字解析 → 静态语义 → TTAC 生成 → 后端代码生成
 *
 * 各 --dump-* 选项只是在不同阶段"开一个窗口"观察中间结果，
 * 不会改变流水线本身的执行逻辑。
 */
typedef struct SemanticCliOptions {
    bool dump_symbols;
    bool dump_bindings;
    bool check_static;
    bool dump_types;
    bool dump_flow;
    bool dump_ttac;
    bool dump_machine;
    bool emit_asm;
    bool emit_system_asm;
    bool emit_coe;
    const char *prgm_path;
    const char *data_path;
    uint32_t data_base_address;
    LanguageProfile profile;
} SemanticCliOptions;

static void print_ttac_validation_failure(
    const TtacValidationResult *validation)
{
    fprintf(stderr, "TTAC validation failed internally: %s",
            ttac_validation_code_text(validation->code));
    if (validation->function_name != NULL)
        fprintf(stderr, ", function=%s", validation->function_name);
    if (validation->block_label != NULL)
        fprintf(stderr, ", block=%s", validation->block_label);
    if (validation->subject_name != NULL)
        fprintf(stderr, ", subject=%s", validation->subject_name);
    fputc('\n', stderr);
}

static bool run_semantic_cli(const AstContext *ast,
                             const SemanticCliOptions *options)
{
    NameResolutionContext names;
    PortCatalog ports;
    StaticAnalysisContext analysis;
    TtacContext ttac;
    TtacValidationResult validation;
    bool names_initialized = false;
    bool ports_initialized = false;
    bool analysis_initialized = false;
    bool ttac_initialized = false;
    bool success = false;

    if (!name_resolution_context_init(&names, 0)) {
        fputs("failed to initialize name-resolution context\n", stderr);
        goto cleanup;
    }
    names_initialized = true;
    if (!port_catalog_init_minisys_rv(&ports)) {
        fputs("failed to initialize port catalog\n", stderr);
        goto cleanup;
    }
    ports_initialized = true;
    if (!name_resolution_run(&names, ast, &ports)) {
        name_diagnostics_print(stderr, ast, &names);
        goto cleanup;
    }
    if ((options->dump_symbols && !symbol_print(stdout, ast, &names)) ||
        (options->dump_bindings && !binding_print(stdout, &names))) {
        fputs("failed to print name-resolution results\n", stderr);
        goto cleanup;
    }
    if (!options->check_static) {
        success = true;
        goto cleanup;
    }
    if (!static_analysis_context_init(&analysis, ast, &names, &ports,
                                      options->profile, 0)) {
        fputs("failed to initialize static-analysis context\n", stderr);
        goto cleanup;
    }
    analysis_initialized = true;
    if (!static_check_pass_a(&analysis) || !static_check_pass_b(&analysis) ||
        !static_check_pass_c(&analysis) || !static_check_mmio(&analysis)) {
        if (static_diagnostic_count(&analysis) != 0) {
            static_diagnostics_print(stderr, ast, &analysis);
        } else {
            fputs("static semantic analysis failed internally\n", stderr);
        }
        goto cleanup;
    }
    if ((options->dump_types &&
         !type_annotations_print(stdout, &analysis)) ||
        (options->dump_flow && !flow_summaries_print(stdout, &analysis))) {
        fputs("failed to print static semantic results\n", stderr);
        goto cleanup;
    }
    if (options->dump_ttac || options->dump_machine || options->emit_asm ||
        options->emit_system_asm || options->emit_coe) {
        if (!ttac_context_init(&ttac, ast, &names, &analysis, 0)) {
            fputs("failed to initialize TTAC context\n", stderr);
            goto cleanup;
        }
        ttac_initialized = true;
        if (!ttac_lower_translation_unit(&ttac, "minic")) {
            fputs("TTAC lowering failed internally\n", stderr);
            goto cleanup;
        }
        if (!ttac_module_validate(&ttac, &validation)) {
            print_ttac_validation_failure(&validation);
            goto cleanup;
        }
        if (options->dump_ttac) {
            if (!ttac_module_print(stdout, ttac.module)) {
                fputs("failed to print TTAC\n", stderr);
                goto cleanup;
            }
        }
        if (options->dump_machine &&
            !minisys_codegen_print_structured(stdout, ttac.module)) {
            fputs("Minisys structured codegen failed internally\n", stderr);
            goto cleanup;
        }
        if (options->emit_asm &&
            !minisys_codegen_print_assembly(stdout, ttac.module,
                                            options->data_base_address)) {
            fputs("Minisys assembly emission failed: invalid data base or "
                  "unresolved runtime/external jump symbol\n", stderr);
            goto cleanup;
        }
    }
    if (options->emit_system_asm || options->emit_coe) {
        MinisysMemoryMap map = minisys_memory_map_default();
        map.data_base = options->data_base_address;
        bool ok = options->emit_coe
            ? minisys_emit_image(ttac.module, &map, options->prgm_path, options->data_path)
            : minisys_codegen_print_system_assembly(stdout, ttac.module, &map);
        if (!ok) {
            fprintf(stderr, "%s:1:1: system-image error: invalid RAM layout, "
                    "undefined target, assembly failure or output failure\n",
                    source_file_name(&ast->source_files, ast->root->span.file));
            goto cleanup;
        }
    }
    success = true;

cleanup:
    if (ttac_initialized) ttac_context_destroy(&ttac);
    if (analysis_initialized) static_analysis_context_destroy(&analysis);
    if (names_initialized) name_resolution_context_destroy(&names);
    if (ports_initialized) port_catalog_destroy(&ports);
    return success;
}

static bool parse_u32_cli_address(const char *text, uint32_t *value_out)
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
    if (errno == ERANGE || end == text || end == NULL || *end != '\0' ||
        value > UINT32_MAX)
        return false;
    *value_out = (uint32_t)value;
    return true;
}

static void print_usage(FILE *stream, const char *program)
{
    fprintf(stream,
            "usage: %s [--dump-ast] [--dump-ast-dot] [--dump-symbols] "
            "[--dump-bindings] [--check-semantics] [--dump-types] "
            "[--dump-flow] [--dump-ttac] [--dump-machine] "
            "[--emit-asm --data-base=ADDR] "
            "[--emit-system-asm|--emit-coe [--data-base=ADDR]] "
            "[--assemble [--output=FILE|--hex-dump|--dump-asm-symbols]] "
            "[--link (--metadata=FILE|--text-bytes=N --text-base=ADDR --data-base=ADDR)\n"
            "       [--runtime=FILE] [--prgmip32=FILE] [--dmem32=FILE]] "
            "[--profile=basic|standard|advanced] "
            "[source.mc]\n"
            "  --dump-ast-dot emits Graphviz DOT without invoking Graphviz; "
            "it cannot be combined with other output options.\n"
            "  --emit-asm requires an explicit 32-bit data byte address; "
            "ADDR accepts decimal or 0x-prefixed hexadecimal. "
            "assembly output is standalone and rejects unresolved "
            "runtime/external jump symbols.\n"
            "  --assemble runs the MiniSys-1A assembler on the input "
            "assembly file; binary output goes to stdout or --output=FILE. "
            "--hex-dump outputs human-readable hex dump; "
            "--dump-asm-symbols outputs the symbol table.\n"
            "  --link merges user binary with optional runtime library "
            "and generates COE memory initialization files.\n"
            "  --emit-system-asm includes startup, guarded stack and runtime; "
            "--emit-coe compiles source to physical ROM/RAM images. "
            "Both use the fixed-home backend, text base 0, data base 0x4000 "
            "(override with --data-base), and initial SP 0x20000.\n"
            "  --metadata=FILE writes section metadata with --assemble, or "
            "validates/uses it with --link. Raw linking without metadata requires "
            "explicit --text-bytes, --text-base and --data-base.\n"
            "  all profiles accept the complete MiniC integer type set; "
            "profile names remain for compatible course-policy options. "
            "definite-assignment analysis is not implemented.\n",
            program);
}

/*
 * main() 的执行流程：
 *
 * 1. 解析 --assemble / --link 等特殊模式（跳过 MiniC 前端）；
 * 2. 否则初始化 AST context 和 Flex 扫描器，调用 yyparse() 构造 AST；
 * 3. 根据 --dump-ast / --dump-symbols / --check-semantics 等选项，
 *    依次运行名字解析、静态语义、TTAC 生成和后端代码生成；
 * 4. 清理资源并返回。
 *
 * --assemble 模式直接把输入当作汇编文本交给汇编器处理；
 * --link 模式读取已汇编的二进制文件并生成 COE 映像。
 * 这两种模式完全绕过 MiniC 前端（lexer/parser/语义分析）。
 */
int main(int argc, char **argv)
{
    AstContext context;
    LexerState lexer_state;
    SourceFileId file;
    yyscan_t scanner = NULL;
    FILE *input = stdin;
    const char *source_name = "<stdin>";
    bool dump_ast = false;
    bool dump_ast_dot = false;
    bool dump_symbols = false;
    bool dump_bindings = false;
    bool check_semantics = false;
    bool dump_types = false;
    bool dump_flow = false;
    bool dump_ttac = false;
    bool dump_machine = false;
    bool emit_asm = false;
    bool emit_system_asm = false;
    bool emit_coe = false;
    const char *metadata_file = NULL;
    bool assemble_mode = false;
    bool link_mode = false;
    bool hex_dump = false;
    bool dump_asm_symbols = false;
    const char *output_file = NULL;
    bool data_base_set = false;
    uint32_t data_base_address = MINISYS_DATA_BASE;
    uint32_t text_base_address = 0x0000;
    bool text_base_set = false;
    size_t text_bytes = 0;
    bool text_bytes_set = false;
    const char *runtime_file = NULL;
    const char *prgmip32_file = "prgmip32.coe";
    const char *dmem32_file = "dmem32.coe";
    LanguageProfile profile = PROFILE_STANDARD;
    int argument = 1;
    int parse_status;
    int result = 1;

    while (argument < argc && strncmp(argv[argument], "--", 2) == 0) {
        if (strcmp(argv[argument], "--help") == 0) {
            print_usage(stdout, argv[0]);
            return 0;
        } else if (strcmp(argv[argument], "--dump-ast") == 0) dump_ast = true;
        else if (strcmp(argv[argument], "--dump-ast-dot") == 0)
            dump_ast_dot = true;
        else if (strcmp(argv[argument], "--dump-symbols") == 0)
            dump_symbols = true;
        else if (strcmp(argv[argument], "--dump-bindings") == 0)
            dump_bindings = true;
        else if (strcmp(argv[argument], "--check-semantics") == 0)
            check_semantics = true;
        else if (strcmp(argv[argument], "--dump-types") == 0) {
            dump_types = true;
            check_semantics = true;
        } else if (strcmp(argv[argument], "--dump-flow") == 0) {
            dump_flow = true;
            check_semantics = true;
        } else if (strcmp(argv[argument], "--dump-ttac") == 0) {
            dump_ttac = true;
            check_semantics = true;
        } else if (strcmp(argv[argument], "--dump-machine") == 0) {
            dump_machine = true;
            check_semantics = true;
        } else if (strcmp(argv[argument], "--emit-asm") == 0) {
            emit_asm = true;
            check_semantics = true;
        } else if (strcmp(argv[argument], "--emit-system-asm") == 0) {
            emit_system_asm = true;
            check_semantics = true;
        } else if (strcmp(argv[argument], "--emit-coe") == 0) {
            emit_coe = true;
            check_semantics = true;
        } else if (strncmp(argv[argument], "--metadata=", 11) == 0) {
            metadata_file = argv[argument] + 11;
        } else if (strcmp(argv[argument], "--assemble") == 0) {
            assemble_mode = true;
        } else if (strcmp(argv[argument], "--link") == 0) {
            link_mode = true;
        } else if (strcmp(argv[argument], "--hex-dump") == 0) {
            hex_dump = true;
        } else if (strcmp(argv[argument], "--dump-asm-symbols") == 0) {
            dump_asm_symbols = true;
        } else if (strncmp(argv[argument], "--output=", 9) == 0) {
            output_file = argv[argument] + 9;
        } else if (strncmp(argv[argument], "--data-base=", 12) == 0) {
            if (data_base_set ||
                !parse_u32_cli_address(argv[argument] + 12,
                                       &data_base_address)) {
                fprintf(stderr, "invalid --data-base value: %s\n",
                        argv[argument] + 12);
                return 2;
            }
            data_base_set = true;
        } else if (strncmp(argv[argument], "--text-base=", 12) == 0) {
            if (text_base_set ||
                !parse_u32_cli_address(argv[argument] + 12,
                                       &text_base_address)) {
                fprintf(stderr, "invalid --text-base value: %s\n",
                        argv[argument] + 12);
                return 2;
            }
            text_base_set = true;
        } else if (strncmp(argv[argument], "--text-bytes=", 13) == 0) {
            char *endptr;
            unsigned long val = strtoul(argv[argument] + 13, &endptr, 0);
            if (*endptr != '\0' || val == 0 || val % 4 != 0) {
                fprintf(stderr, "invalid --text-bytes value: %s\n",
                        argv[argument] + 13);
                return 2;
            }
            text_bytes = (size_t)val;
            text_bytes_set = true;
        } else if (strncmp(argv[argument], "--runtime=", 10) == 0) {
            runtime_file = argv[argument] + 10;
        } else if (strncmp(argv[argument], "--prgmip32=", 11) == 0) {
            prgmip32_file = argv[argument] + 11;
        } else if (strncmp(argv[argument], "--dmem32=", 9) == 0) {
            dmem32_file = argv[argument] + 9;
        } else if (strcmp(argv[argument], "--profile=basic") == 0)
            profile = PROFILE_BASIC;
        else if (strcmp(argv[argument], "--profile=standard") == 0)
            profile = PROFILE_STANDARD;
        else if (strcmp(argv[argument], "--profile=advanced") == 0)
            profile = PROFILE_ADVANCED;
        else {
            fprintf(stderr, "unknown option: %s\n", argv[argument]);
            return 2;
        }
        argument++;
    }
    if (dump_ast_dot &&
        (dump_ast || dump_symbols || dump_bindings || check_semantics ||
         emit_asm || assemble_mode || link_mode || hex_dump ||
         dump_asm_symbols || output_file != NULL)) {
        fputs("--dump-ast-dot cannot be combined with other output options\n",
              stderr);
        return 2;
    }
    if ((emit_system_asm || emit_coe) &&
        (emit_asm || (emit_system_asm && emit_coe) || assemble_mode || link_mode ||
         dump_ast || dump_ast_dot || dump_symbols || dump_bindings || dump_types ||
         dump_flow || dump_ttac || dump_machine || hex_dump || dump_asm_symbols ||
         output_file != NULL || text_base_set || text_bytes_set || runtime_file != NULL)) {
        fputs("system image output cannot be combined with other output/layout modes\n", stderr);
        return 2;
    }
    if (metadata_file != NULL && (!assemble_mode && !link_mode)) {
        fputs("--metadata requires --assemble or --link\n", stderr);
        return 2;
    }
    if (text_base_set && !assemble_mode && !link_mode) {
        fputs("--text-base requires --assemble or --link\n", stderr);
        return 2;
    }
    if (emit_asm && !data_base_set) {
        fputs("--emit-asm requires --data-base=ADDR\n", stderr);
        return 2;
    }
    if (!emit_asm && !emit_system_asm && !emit_coe && !assemble_mode && !link_mode && data_base_set) {
        fputs("--data-base requires --emit-asm, --emit-system-asm, --emit-coe, --assemble or --link\n", stderr);
        return 2;
    }
    if (emit_asm &&
        (dump_ast || dump_ast_dot || dump_symbols || dump_bindings ||
         dump_types || dump_flow || dump_ttac || dump_machine)) {
        fputs("--emit-asm cannot be combined with dump output options\n",
              stderr);
        return 2;
    }
    if (assemble_mode &&
        (dump_ast || dump_ast_dot || dump_symbols || dump_bindings ||
         dump_types || dump_flow || dump_ttac || dump_machine || emit_asm)) {
        fputs("--assemble cannot be combined with other output options\n",
              stderr);
        return 2;
    }
    if ((hex_dump || dump_asm_symbols) && !assemble_mode) {
        fputs("--hex-dump and --dump-asm-symbols require --assemble\n",
              stderr);
        return 2;
    }
    if ((hex_dump || dump_asm_symbols) && output_file != NULL) {
        fputs("--hex-dump and --dump-asm-symbols cannot be combined with --output\n",
              stderr);
        return 2;
    }
    if (hex_dump && dump_asm_symbols) {
        fputs("--hex-dump and --dump-asm-symbols are mutually exclusive\n",
              stderr);
        return 2;
    }
    if (link_mode &&
        (dump_ast || dump_ast_dot || dump_symbols || dump_bindings ||
         dump_types || dump_flow || dump_ttac || dump_machine || emit_asm ||
         assemble_mode || hex_dump || dump_asm_symbols)) {
        fputs("--link cannot be combined with other output options\n",
              stderr);
        return 2;
    }
    if (link_mode && metadata_file == NULL &&
        (!text_bytes_set || !text_base_set || !data_base_set)) {
        fputs("--link requires --metadata=FILE or explicit --text-bytes, "
              "--text-base and --data-base\n", stderr);
        return 2;
    }
    if (argc - argument > 1) {
        print_usage(stderr, argv[0]);
        return 2;
    }
    /* Do not truncate an input or reuse one path for multiple artifacts. */
    const char *input_path = argument < argc ? argv[argument] : NULL;
    if (((link_mode || emit_coe) &&
         (strcmp(prgmip32_file, dmem32_file) == 0 ||
          (input_path != NULL && (strcmp(prgmip32_file, input_path) == 0 ||
                                 strcmp(dmem32_file, input_path) == 0)) ||
          (metadata_file != NULL && (strcmp(prgmip32_file, metadata_file) == 0 ||
                                    strcmp(dmem32_file, metadata_file) == 0)))) ||
        (assemble_mode &&
         ((output_file != NULL && input_path != NULL && strcmp(output_file, input_path) == 0) ||
          (metadata_file != NULL &&
           ((input_path != NULL && strcmp(metadata_file, input_path) == 0) ||
            (output_file != NULL && strcmp(metadata_file, output_file) == 0)))))) {
        fputs("input and output artifact paths must be distinct\n", stderr);
        return 2;
    }
    if (argument < argc) {
        source_name = argv[argument];
        input = fopen(source_name, "rb");
        if (input == NULL) {
            perror(source_name);
            return 2;
        }
    }

    /* --link 模式：读取用户二进制 + 运行时库，生成 COE */
    if (link_mode) {
        size_t user_size;
        uint8_t *user_binary = linker_read_file(source_name, &user_size);
        if (user_binary == NULL) {
            fprintf(stderr, "failed to read user binary: %s\n", source_name);
            return 2;
        }
        if (input != stdin) fclose(input);
        if (metadata_file != NULL) {
            LinkerMetadata m;
            FILE *metadata = fopen(metadata_file, "r");
            bool valid = metadata != NULL && linker_metadata_read(metadata, &m);
            if (metadata != NULL) fclose(metadata);
            if (!valid || m.text_bytes + m.data_bytes != user_size ||
                m.checksum != linker_checksum(user_binary, user_size) ||
                (text_bytes_set && text_bytes != m.text_bytes) ||
                (text_base_set && text_base_address != m.text_base) ||
                (data_base_set && data_base_address != m.data_base)) {
                fprintf(stderr, "%s:1:1: link error: inconsistent image metadata\n", source_name);
                free(user_binary);
                return 2;
            }
            text_bytes = m.text_bytes;
            text_base_address = m.text_base;
            data_base_address = m.data_base;
        }
        if (text_bytes > user_size) {
            fprintf(stderr, "--text-bytes=%zu exceeds file size %zu\n",
                    text_bytes, user_size);
            free(user_binary);
            return 2;
        }

        size_t runtime_size = 0;
        uint8_t *runtime_binary = NULL;
        if (runtime_file != NULL) {
            runtime_binary = linker_read_file(runtime_file, &runtime_size);
            if (runtime_binary == NULL) {
                fprintf(stderr, "failed to read runtime binary: %s\n",
                        runtime_file);
                free(user_binary);
                return 2;
            }
        }

        LinkerConfig config;
        config.text_base = text_base_address;
        config.data_base = data_base_address;
        config.coe_depth = LINKER_DEFAULT_COE_DEPTH;

        LinkerResult link_result;
        bool ok = linker_link(user_binary, user_size, text_bytes,
                              runtime_binary, runtime_size, &config,
                              prgmip32_file, dmem32_file, &link_result);
        if (!ok) {
            fprintf(stderr, "link failed\n");
            free(user_binary);
            free(runtime_binary);
            return 1;
        }

        fprintf(stderr,
                "link ok: %zu user text words, %zu user data bytes, "
                "%zu runtime words -> %s, %s\n",
                link_result.user_text_words, link_result.user_data_bytes,
                link_result.runtime_text_words,
                prgmip32_file, dmem32_file);

        free(user_binary);
        free(runtime_binary);
        return 0;
    }

    /* --assemble 模式：直接运行汇编器，跳过 MiniC 前端 */
    if (assemble_mode) {
        /* 读取整个输入文件 */
        fseek(input, 0, SEEK_END);
        long fsize = ftell(input);
        fseek(input, 0, SEEK_SET);
        char *asm_source = malloc((size_t)fsize + 1);
        if (asm_source == NULL) {
            fprintf(stderr, "memory allocation failed\n");
            if (input != stdin) fclose(input);
            return 2;
        }
        if (fread(asm_source, 1, (size_t)fsize, input) != (size_t)fsize) {
            fprintf(stderr, "failed to read input\n");
            free(asm_source);
            if (input != stdin) fclose(input);
            return 2;
        }
        asm_source[fsize] = '\0';
        if (input != stdin) fclose(input);

        MinisysAssembler asm_ctx;
        minisys_assembler_init(&asm_ctx, text_base_address, data_base_address);
        if (!minisys_assemble_string(&asm_ctx, asm_source)) {
            fprintf(stderr, "assembly error: %s (line %u)\n",
                    minisys_assembler_error(&asm_ctx), asm_ctx.error_line);
            free(asm_source);
            minisys_assembler_destroy(&asm_ctx);
            return 1;
        }
        free(asm_source);

        if (data_base_set && asm_ctx.data_base != data_base_address) {
            fprintf(stderr, "%s:1:1: assembly error: .data and --data-base disagree\n", source_name);
            minisys_assembler_destroy(&asm_ctx);
            return 2;
        }
        if (metadata_file != NULL) {
            FILE *metadata = fopen(metadata_file, "w");
            bool ok = metadata != NULL && minisys_write_assembly_metadata(metadata, &asm_ctx);
            if (metadata != NULL && fclose(metadata) != 0) ok = false;
            if (!ok) {
                minisys_assembler_destroy(&asm_ctx);
                return 2;
            }
        }
        /* 输出 */
        if (hex_dump) {
            if (!minisys_assembler_write_hex_dump(&asm_ctx, stdout)) {
                fprintf(stderr, "failed to write hex dump\n");
                minisys_assembler_destroy(&asm_ctx);
                return 1;
            }
        } else if (dump_asm_symbols) {
            if (!minisys_assembler_write_symbol_table(&asm_ctx, stdout)) {
                fprintf(stderr, "failed to write symbol table\n");
                minisys_assembler_destroy(&asm_ctx);
                return 1;
            }
        } else {
            /* 二进制输出 */
            FILE *out = stdout;
            if (output_file != NULL) {
                out = fopen(output_file, "wb");
                if (out == NULL) {
                    perror(output_file);
                    minisys_assembler_destroy(&asm_ctx);
                    return 2;
                }
            }
            if (!minisys_assembler_write_binary(&asm_ctx, out)) {
                fprintf(stderr, "failed to write binary output\n");
                if (output_file != NULL) fclose(out);
                minisys_assembler_destroy(&asm_ctx);
                return 1;
            }
            if (output_file != NULL) fclose(out);
        }
        minisys_assembler_destroy(&asm_ctx);
        return 0;
    }

    if (!ast_context_init(&context, 0)) {
        fprintf(stderr, "failed to initialize AST context\n");
        if (input != stdin) {
            fclose(input);
        }
        return 2;
    }
    file = source_file_add(&context.source_files, source_name);
    lexer_state_init(&lexer_state, &context, file);
    if (file == 0 || yylex_init_extra(&lexer_state, &scanner) != 0) {
        fprintf(stderr, "failed to initialize lexer\n");
        goto cleanup;
    }
    yyset_in(input, scanner);
    parse_status = yyparse(&context, scanner);
    if (parse_status != 0 || context.failed || context.root == NULL) {
        goto cleanup;
    }
    if (dump_ast && !ast_print(stdout, &context, context.root)) {
        fprintf(stderr, "failed to print AST\n");
        goto cleanup;
    }
    if (dump_ast_dot && !ast_dot_print(stdout, &context, context.root)) {
        fprintf(stderr, "failed to print AST as Graphviz DOT\n");
        goto cleanup;
    }
    if (dump_symbols || dump_bindings || check_semantics) {
        SemanticCliOptions options = {
            dump_symbols, dump_bindings, check_semantics, dump_types,
            dump_flow, dump_ttac, dump_machine, emit_asm, emit_system_asm,
            emit_coe, prgmip32_file, dmem32_file, data_base_address,
            profile
        };

        if (run_semantic_cli(&context, &options)) result = 0;
        goto cleanup;
    }
    result = 0;

cleanup:
    if (scanner != NULL) {
        yylex_destroy(scanner);
    }
    if (input != stdin) {
        fclose(input);
    }
    ast_context_destroy(&context);
    return result;
}
