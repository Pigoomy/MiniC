/**
 * MiniC 名字解析与规范符号
 *
 * 按源码顺序建立对象/函数两个命名空间；函数形参与顶层局部声明共用作用域。
 * AST、端口目录均为借用；符号、绑定和诊断由本上下文拥有，不改写 AST。
 */
#ifndef MINIC_NAME_RESOLUTION_H
#define MINIC_NAME_RESOLUTION_H
#include "semantic.h"
#include "mmio_check.h"

typedef enum NameSymbolKind { NAME_OBJECT, NAME_FUNCTION } NameSymbolKind;
typedef enum NameStorage { NAME_GLOBAL, NAME_LOCAL, NAME_PARAMETER } NameStorage;

typedef struct NameSymbol {
    size_t id;
    const char *name;
    NameSymbolKind kind;
    NameStorage storage;
    size_t scope;                    /* SIZE_MAX 表示文件作用域。 */
    AstTypeSpec type;                /* 对象元素类型或函数返回类型。 */
    bool is_array;
    const AstNode *declaration;      /* 首个声明，函数原型合并后仍保持稳定。 */
    const AstNodeList *parameters;   /* 仅用于函数；名称与数组长度不参与兼容性。 */
    const AstFunctionDef *definition;
    size_t definition_count;
    struct NameSymbol *next;
} NameSymbol;

typedef struct NameBinding {
    const AstNode *node;
    const NameSymbol *symbol;
    const PortEntry *port;           /* 仅 $ 的预定义名称地址使用。 */
} NameBinding;

typedef struct SemanticIndex SemanticIndex;
typedef struct NameTable NameTable;
typedef struct NameResolutionContext {
    AstContext storage;
    const AstContext *ast;
    const PortCatalog *ports;
    NameSymbol *symbols;
    NameSymbol *symbols_tail;
    size_t symbol_count;
    SemanticDiagnostics diagnostics;
    bool failed;                    /* 内存/容量失败，不代表源程序有错。 */
    bool ran;
    SemanticIndex *index;            /* 内部树索引，不依赖 AST 输出模块。 */
    NameTable *table;
} NameResolutionContext;

bool name_resolution_context_init(NameResolutionContext *context, size_t block_size);
void name_resolution_context_destroy(NameResolutionContext *context);
/* 输入必须是成功解析的、无环且未修改的翻译单元。
 * 一次上下文对应一次分析；重复分析相同输入返回已有结论。
 * AST/目录须活到本上下文及所有借用它的分析上下文销毁之后。
 */
bool name_resolution_run(NameResolutionContext *context, const AstContext *ast,
                         const PortCatalog *ports);
const NameBinding *name_binding_find(const NameResolutionContext *context, const AstNode *node);
size_t name_diagnostic_count(const NameResolutionContext *context);
bool name_diagnostics_print(FILE *stream, const AstContext *ast,
                             const NameResolutionContext *context);
#endif
