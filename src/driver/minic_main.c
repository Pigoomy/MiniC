/**
 * MiniC 前端命令行入口
 *
 * 默认执行完整必做静态语义；AST 输出和 --check-syntax 仍可单独检查解析阶段。
 * 驱动只组合各阶段公开接口，minic.y 不包含语义或目标平台依赖。
 */
#include "parser.h"
#include "ast_print.h"
#include "ast_dot.h"
#include "type_check.h"
#include "symbol_print.h"
#include "type_print.h"
#include <stdlib.h>
#include <string.h>

typedef enum OutputMode {
    OUTPUT_NONE, OUTPUT_AST, OUTPUT_DOT, OUTPUT_SYMBOLS,
    OUTPUT_BINDINGS, OUTPUT_TYPES, OUTPUT_FLOW
} OutputMode;

static void print_usage(const char *program)
{
    printf("usage: %s [--check-syntax | --check-semantics] "
           "[--dump-ast | --dump-ast-dot | --dump-symbols | --dump-bindings | --dump-types | --dump-flow] "
           "[--ports=FILE] [source.mc | -]\n"
           "Default: check all mandatory static semantics. AST dumps check syntax only.\n"
           "Symbol/binding dumps check names; type/flow dumps check all static semantics.\n"
           "Port catalog: NAME ADDRESS WIDTH r|w|rw per line, with # comments; default empty.\n"
           "Read stdin when no file is given or the file is '-'.\n", program);
}

/* 名称错误不阻止其他节点接受类型/流检查；只对资源失败提前结束。 */
static int run_semantics(const AstContext *ast, const PortCatalog *ports,
                          OutputMode mode, bool full_check)
{
    NameResolutionContext names;
    StaticAnalysisContext analysis;
    bool analysis_ready = false;
    bool success;
    int result = 1;
    name_resolution_context_init(&names, 0);
    success = name_resolution_run(&names, ast, ports);
    if (names.failed) { result = 2; goto cleanup; }
    if (full_check) {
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
    switch (mode) {
    case OUTPUT_SYMBOLS: success = symbol_print(stdout, ast, &names); break;
    case OUTPUT_BINDINGS: success = binding_print(stdout, &names); break;
    case OUTPUT_TYPES: success = type_annotations_print(stdout, &analysis); break;
    case OUTPUT_FLOW: success = flow_summaries_print(stdout, &analysis); break;
    default: break;
    }
    result = success ? 0 : 2;
cleanup:
    if (result == 2) fputs("failed to allocate or write semantic analysis resources\n", stderr);
    if (analysis_ready) static_analysis_context_destroy(&analysis);
    name_resolution_context_destroy(&names);
    return result;
}

int main(int argc, char **argv)
{
    static const char *const dump_options[] = {
        "--dump-ast", "--dump-ast-dot", "--dump-symbols",
        "--dump-bindings", "--dump-types", "--dump-flow"
    };
    AstContext context;
    PortCatalog ports;
    FILE *input = stdin;
    const char *path = NULL;
    const char *ports_path = NULL;
    OutputMode mode = OUTPUT_NONE;
    int explicit_check = 0; /* 0 自动，1 仅语法，2 完整语义。 */
    int result = 2;
    int argument;

    for (argument = 1; argument < argc; argument++) {
        const char *option = argv[argument];
        size_t dump;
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
            if (ports_path != NULL || option[8] == '\0') { fputs("invalid or repeated --ports option\n", stderr); return 2; }
            ports_path = option + 8;
            continue;
        }
        for (dump = 0; dump < sizeof(dump_options) / sizeof(dump_options[0]); dump++)
            if (strcmp(option, dump_options[dump]) == 0) break;
        if (dump < sizeof(dump_options) / sizeof(dump_options[0])) {
            if (mode != OUTPUT_NONE) { fputs("choose exactly one dump option\n", stderr); return 2; }
            mode = (OutputMode)(dump + 1);
        } else if (option[0] == '-' && strcmp(option, "-") != 0) {
            fprintf(stderr, "unknown or not-yet-implemented option: %s\n", option); return 2;
        } else if (path != NULL) {
            fputs("only one input file is supported\n", stderr); return 2;
        } else path = option;
    }
    if (explicit_check == 1 && mode >= OUTPUT_SYMBOLS) {
        fputs("semantic dumps cannot be combined with --check-syntax\n", stderr); return 2;
    }
    if (path != NULL && strcmp(path, "-") != 0) {
        input = fopen(path, "rb");
        if (input == NULL) { perror(path); return 2; }
    }
    ast_context_init(&context, 0);
    port_catalog_init_minisys_rv(&ports);
    switch (minic_parse_stream(&context, input, input == stdin ? "<stdin>" : path)) {
    case MINIC_PARSE_OK: {
        bool full_check = explicit_check == 2 || mode == OUTPUT_TYPES || mode == OUTPUT_FLOW ||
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
        if (check_names) result = run_semantics(&context, &ports, mode, full_check);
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
