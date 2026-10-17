/**
 * MiniC 端口目录与统一地址访问检查
 *
 * 目录是编译环境配置，不是所有 $ 地址的白名单。
 * Minisys-RV 的最终端口表尚未冻结，默认目录为空，不沿用旧平台地址。
 */
#ifndef MINIC_MMIO_CHECK_H
#define MINIC_MMIO_CHECK_H
#include "ast.h"
#include <stdio.h>

typedef struct PortEntry {
    const char *name;
    uint32_t address;
    unsigned width;
    bool readable;
    bool writable;
    struct PortEntry *next;
} PortEntry;

typedef struct PortCatalog {
    AstContext storage;
    PortEntry *head;
    PortEntry *tail;
    size_t count;
} PortCatalog;

bool port_catalog_init(PortCatalog *catalog);
/* 保留既有入口；当前仅初始化空目录，不声称已经实现板级端口映射。 */
bool port_catalog_init_minisys_rv(PortCatalog *catalog);
void port_catalog_destroy(PortCatalog *catalog);
/* 拥有名称副本；重复名称/地址或非法配置返回 false，不改变已有目录。 */
bool port_catalog_add(PortCatalog *catalog, const char *name, uint32_t address,
                      unsigned width, bool readable, bool writable);
const PortEntry *port_catalog_find_name(const PortCatalog *catalog, const char *name);
const PortEntry *port_catalog_find_address(const PortCatalog *catalog, uint32_t address);
/* 配置每行 NAME ADDRESS WIDTH r|w|rw，支持 # 注释；成功后原子替换目录。
 * ADDRESS 接受十进制或 0x 十六进制；失败保留原目录，errors 可为 NULL。
 */
bool port_catalog_load(PortCatalog *catalog, FILE *input, FILE *errors);

struct StaticAnalysisContext;
bool static_check_mmio(struct StaticAnalysisContext *context);
#endif
