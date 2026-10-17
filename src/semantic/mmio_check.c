/**
 * 端口目录配置与 $ 静态访问检查
 *
 * 动态 int 地址始终按动态地址处理，不根据先前赋值推断端口、权限或对齐。
 * 静态偶地址即使不命中目录也合法；目录只提供保留名称和命中后的访问约束。
 */
#include "semantic_internal.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

bool port_catalog_init(PortCatalog *catalog)
{
    if (catalog == NULL) return false;
    memset(catalog, 0, sizeof(*catalog));
    return ast_context_init(&catalog->storage, 0);
}

bool port_catalog_init_minisys_rv(PortCatalog *catalog)
{
    return port_catalog_init(catalog);
}

void port_catalog_destroy(PortCatalog *catalog)
{
    if (catalog == NULL) return;
    ast_context_destroy(&catalog->storage);
    memset(catalog, 0, sizeof(*catalog));
}

const PortEntry *port_catalog_find_name(const PortCatalog *catalog, const char *name)
{
    const PortEntry *entry;
    if (catalog == NULL || name == NULL) return NULL;
    for (entry = catalog->head; entry != NULL; entry = entry->next)
        if (strcmp(entry->name, name) == 0) return entry;
    return NULL;
}

const PortEntry *port_catalog_find_address(const PortCatalog *catalog, uint32_t address)
{
    const PortEntry *entry;
    if (catalog == NULL) return NULL;
    for (entry = catalog->head; entry != NULL; entry = entry->next)
        if (entry->address == address) return entry;
    return NULL;
}

static bool valid_port_name(const char *name)
{
    static const char *const keywords[] = {
        "void", "int", "short", "char", "if", "else", "while", "break", "continue", "return"
    };
    const unsigned char *character = (const unsigned char *)name;
    size_t index;
    /* 与 minic.l 的 ASCII 标识符规则一致，不受宿主 locale 影响。 */
    if (name == NULL || !((*character >= 'A' && *character <= 'Z') ||
        (*character >= 'a' && *character <= 'z') || *character == '_')) return false;
    for (character++; *character != 0; character++)
        if (!((*character >= 'A' && *character <= 'Z') || (*character >= 'a' && *character <= 'z') ||
              (*character >= '0' && *character <= '9') || *character == '_')) return false;
    for (index = 0; index < sizeof(keywords) / sizeof(keywords[0]); index++)
        if (strcmp(name, keywords[index]) == 0) return false;
    return true;
}

bool port_catalog_add(PortCatalog *catalog, const char *name, uint32_t address,
                      unsigned width, bool readable, bool writable)
{
    PortEntry *entry;
    const char *copy;
    if (catalog == NULL || !valid_port_name(name) || width == 0 || (!readable && !writable) ||
        port_catalog_find_name(catalog, name) != NULL ||
        port_catalog_find_address(catalog, address) != NULL) return false;
    if (catalog->count == SIZE_MAX) { catalog->storage.failed = true; return false; }
    copy = ast_context_strdup(&catalog->storage, name);
    entry = ast_context_alloc(&catalog->storage, sizeof(*entry));
    if (copy == NULL || entry == NULL) return false;
    *entry = (PortEntry){copy, address, width, readable, writable, NULL};
    if (catalog->tail == NULL) catalog->head = entry;
    else catalog->tail->next = entry;
    catalog->tail = entry;
    catalog->count++;
    return true;
}

static bool parse_u32(const char *text, uint32_t *value)
{
    unsigned long long number;
    char *end;
    int base;
    if (text == NULL || text[0] < '0' || text[0] > '9') return false;
    base = text[0] == '0' && (text[1] == 'x' || text[1] == 'X') ? 16 : 10;
    errno = 0;
    number = strtoull(text, &end, base);
    if (errno == ERANGE || end == text || *end != '\0' || number > UINT32_MAX) return false;
    *value = (uint32_t)number;
    return true;
}

bool port_catalog_load(PortCatalog *catalog, FILE *input, FILE *errors)
{
    PortCatalog temporary;
    char line[4096];
    size_t line_number = 0;
    if (catalog == NULL || input == NULL) return false;
    port_catalog_init(&temporary);
    while (fgets(line, sizeof(line), input) != NULL) {
        char *fields[5];
        size_t field_count = 0;
        char *cursor = line;
        char *comment = strchr(line, '#');
        uint32_t address;
        uint32_t width;
        bool readable;
        bool writable;
        line_number++;
        if (strchr(line, '\n') == NULL && !feof(input)) goto cleanup;
        if (comment != NULL) *comment = '\0';
        while (*cursor != '\0') {
            while (isspace((unsigned char)*cursor)) cursor++;
            if (*cursor == '\0') break;
            if (field_count == 5) goto cleanup;
            fields[field_count++] = cursor;
            while (*cursor != '\0' && !isspace((unsigned char)*cursor)) cursor++;
            if (*cursor != '\0') *cursor++ = '\0';
        }
        if (field_count == 0) continue;
        if (field_count != 4 || !parse_u32(fields[1], &address) || !parse_u32(fields[2], &width)) goto cleanup;
        readable = strcmp(fields[3], "r") == 0 || strcmp(fields[3], "rw") == 0;
        writable = strcmp(fields[3], "w") == 0 || strcmp(fields[3], "rw") == 0;
        if (!port_catalog_add(&temporary, fields[0], address, (unsigned)width, readable, writable)) goto cleanup;
    }
    if (ferror(input)) goto cleanup;
    port_catalog_destroy(catalog);
    *catalog = temporary;
    return true;
cleanup:
    if (errors != NULL)
        fprintf(errors, "port catalog:%zu: invalid entry, duplicate name/address, I/O or resource failure\n", line_number);
    /* 临时目录失败不会破坏调用者原有配置。 */
    port_catalog_destroy(&temporary);
    return false;
}

bool static_check_mmio(StaticAnalysisContext *context)
{
    size_t index;
    if (context == NULL || context->failed || !(context->completed_passes & STATIC_PASS_B)) return false;
    if (context->completed_passes & STATIC_PASS_MMIO) return context->diagnostics.count == 0;
    for (index = 0; index < context->node_count && !context->failed; index++) {
        StaticNodeInfo *info = &context->nodes[index];
        const AstNode *node = info->node;
        const AstMmioAddress *address;
        const StaticNodeInfo *address_info;
        const PortEntry *port;
        bool writing = node->kind == AST_MMIO_LOCATION;
        if (node->kind != AST_MMIO_READ_EXPR && !writing) continue;
        address = writing ? ((const AstMmioLocation *)node)->address : ((const AstMmioReadExpr *)node)->address;
        address_info = semantic_info(context, (const AstNode *)address);
        if (!address_info->valid || !address_info->address_known) continue;
        if (address_info->address_bits & UINT32_C(1)) {
            static_report(context, (const AstNode *)address, "SS-MMIO-02", "static $ address must be two-byte aligned");
            info->valid = false;
        }
        port = port_catalog_find_address(context->ports, address_info->address_bits);
        if (port == NULL) continue;
        if (port->width != 16) {
            static_report(context, node, "SS-MMIO-03", "port '%s' does not have 16-bit width", port->name);
            info->valid = false;
        }
        if (writing ? !port->writable : !port->readable) {
            static_report(context, node, "SS-MMIO-03", "port '%s' is not %s", port->name,
                          writing ? "writable" : "readable");
            info->valid = false;
        }
    }
    context->completed_passes |= STATIC_PASS_MMIO;
    return !context->failed && context->diagnostics.count == 0;
}
