/**
 * MiniC AST 基础类型与上下文
 *
 * 本文件提供词法/语法阶段的公共基础设施与完整语法树结构：
 *   - 源文件编号、源位置和源文件名表；
 *   - 基础类型标记和整数字面量的词法记录；
 *   - AST 上下文、节点、节点列表和构造接口。
 *
 * 实现边界：
 *   AST 只记录源程序结构，不进行名称绑定、表达式类型推导或目标地址布局。
 *   节点、列表单元和文本由 AstContext 的 arena 统一拥有，不单独释放。
 */

#ifndef MINIC_AST_H
#define MINIC_AST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ============================================================================
 * 第一部分：源文件、位置与区间
 * ============================================================================
 * SourceFileId 从 1 开始，0 保留为无效编号。
 * 位置使用从 1 开始的行号和列号，区间采用半开形式 [begin, end)。
 */
typedef uint32_t SourceFileId;

typedef struct SourcePosition {
    /* 使用 unsigned，与 minic.l/minic.y 中诊断输出的 %u 格式一致。 */
    unsigned line;
    unsigned column;
} SourcePosition;

typedef struct SourceSpan {
    SourceFileId file;
    SourcePosition begin;
    SourcePosition end;
} SourceSpan;

/* 合并同一文件内按源码顺序排列的区间，取 first.begin 到 last.end。 */
SourceSpan source_span_join(SourceSpan first, SourceSpan last);

/* 源文件表拥有文件名副本，调用者不应直接修改这些成员。
 * 编号 id 对应 names[id - 1]；扩容不会改变已返回的文件编号或文件名指针。
 */
typedef struct SourceFileTable {
    char **names;
    size_t count;
    size_t capacity;
} SourceFileTable;

/* 初始化空表，不申请内存。不得对尚未销毁的已用表重复初始化。 */
void source_file_table_init(SourceFileTable *table);

/* 释放表及文件名副本，并恢复为空表；允许重复销毁空表。 */
void source_file_table_destroy(SourceFileTable *table);

/**
 * source_file_add: 注册输入文件名
 *
 * 文件名会被复制，因此不要求调用者的 name 在返回后继续有效。
 * 每次成功注册分配一个新编号，即使文件名相同也不合并输入实例。
 *
 * @return 非零文件编号；空参数、内存不足或编号/容量溢出时返回 0
 *
 * 失败不增加 count，也不使已有编号或文件名失效。函数不持有 AstContext，
 * 因此失败通过返回值报告，由驱动检查，不直接修改 context->failed。
 */
SourceFileId source_file_add(SourceFileTable *table, const char *name);

/* 返回借用的文件名，直到表销毁前有效；无效编号或空表指针返回 NULL。 */
const char *source_file_name(const SourceFileTable *table, SourceFileId file);

/* ============================================================================
 * 第二部分：类型标记与整数字面量记录
 * ============================================================================
 * AstTypeSpec 表示源程序中的声明类型，不等同于后续 TTAC 的类型系统。
 */
typedef enum AstTypeSpec {
    AST_TYPE_VOID,
    AST_TYPE_INT,
    AST_TYPE_SHORT,
    AST_TYPE_CHAR
} AstTypeSpec;

/* 枚举值必须等于实际进制：minic.l 直接用 base 进行除法和累加。 */
typedef enum AstIntegerBase {
    AST_INTEGER_DECIMAL = 10,
    AST_INTEGER_HEXADECIMAL = 16
} AstIntegerBase;

typedef struct AstIntegerLexeme {
    const char *text;         /* 上下文拥有的原始文本，不借用 Flex 的 yytext。 */
    AstIntegerBase base;      /* 十进制或十六进制。 */
    uint64_t magnitude;      /* 不带正负号的数值大小。 */
    bool magnitude_overflow; /* 超出 uint64_t 时为 true，此时 magnitude 不可用。 */
} AstIntegerLexeme;

/* Bison 的 YYSTYPE 和下方具体节点结构共同使用的前向声明。 */
typedef struct AstNode AstNode;
typedef struct AstNodeList AstNodeList;
typedef struct AstMmioAddress AstMmioAddress;

/* ============================================================================
 * 第三部分：上下文与 arena 内存管理
 * ============================================================================
 * arena 按块分配、不移动已有数据，销毁上下文时统一释放。
 * 词法阶段只在其中保存文本；后续也可用于满足 max_align_t 对齐的 AST 结点。
 */
typedef struct AstArenaBlock AstArenaBlock;

typedef struct AstContext {
    SourceFileTable source_files;
    AstNode *root;          /* 成功解析后的翻译单元；解析失败时为 NULL。 */
    bool failed;            /* arena 分配/容量或参数失败的粘滞标记，不表示词法错误。 */

    /* arena 内部管理字段，调用者不应直接修改。 */
    AstArenaBlock *arena_blocks;
    size_t arena_block_size;
} AstContext;

/**
 * ast_context_init: 初始化空上下文
 *
 * @param context           待初始化的上下文
 * @param arena_block_size  默认块容量（字节），0 表示使用内部默认值
 * @return context 非空时返回 true；初始化本身不申请内存
 *
 * 不得对尚未销毁的已用上下文重复初始化；块容量只是分配策略，不是总量上限。
 */
bool ast_context_init(AstContext *context, size_t arena_block_size);

/* 统一释放文件名和 arena，恢复为空状态；允许空指针或重复销毁。 */
void ast_context_destroy(AstContext *context);

/**
 * ast_context_alloc: 在上下文中分配一段未初始化的存储
 *
 * 返回地址满足 max_align_t 对齐，直到上下文销毁前有效，不得单独 free。
 * size 为 0 时按 1 字节处理。内存不足或容量计算溢出时设置 failed 并返回 NULL；
 * failed 已置位时不再继续分配。context 为空时直接返回 NULL。
 */
void *ast_context_alloc(AstContext *context, size_t size);

/* 复制以 '\0' 结尾的文本到 arena；返回值的生命周期与上下文相同。
 * text 为空或分配失败时返回 NULL，并对非空上下文设置 failed。
 */
const char *ast_context_strdup(AstContext *context, const char *text);

/* ============================================================================
 * 第四部分：公共节点头、操作符与有序列表
 * ============================================================================
 * 每个具体节点的第一个成员均为 AstNode base，可通过 AstNode* 统一遍历，
 * 再根据 kind 转回实际结构。span 始终记录源区间，不存放汇编地址或栈偏移。
 */
typedef enum AstNodeKind {
    AST_TRANSLATION_UNIT,
    AST_VAR_DECL, AST_ARRAY_DECL, AST_PARAM_DECL,
    AST_FUNCTION_DECL, AST_FUNCTION_DEF,
    AST_EMPTY_STMT, AST_EXPR_STMT, AST_ASSIGN_STMT, AST_COMPOUND_STMT,
    AST_IF_STMT, AST_WHILE_STMT, AST_BREAK_STMT, AST_CONTINUE_STMT, AST_RETURN_STMT,
    AST_INTEGER_EXPR, AST_NAME_EXPR, AST_PAREN_EXPR, AST_UNARY_EXPR, AST_BINARY_EXPR,
    AST_ARRAY_SUBSCRIPT_EXPR, AST_CALL_EXPR,
    AST_MMIO_ADDRESS, AST_MMIO_READ_EXPR, AST_MMIO_LOCATION
} AstNodeKind;

struct AstNode {
    AstNodeKind kind;
    SourceSpan span;
};

typedef enum AstUnaryOp {
    AST_UNARY_PLUS, AST_UNARY_NEGATE, AST_UNARY_LOGICAL_NOT, AST_UNARY_BITWISE_NOT,
    AST_UNARY_PRE_INCREMENT, AST_UNARY_PRE_DECREMENT
} AstUnaryOp;

typedef enum AstBinaryOp {
    AST_BINARY_ADD, AST_BINARY_SUB, AST_BINARY_MUL, AST_BINARY_DIV, AST_BINARY_REM,
    AST_BINARY_SHIFT_LEFT, AST_BINARY_SHIFT_RIGHT_ARITHMETIC,
    AST_BINARY_SHIFT_RIGHT_LOGICAL,
    AST_BINARY_LT, AST_BINARY_GT, AST_BINARY_LE, AST_BINARY_GE,
    AST_BINARY_EQ, AST_BINARY_NE,
    AST_BINARY_BIT_AND, AST_BINARY_BIT_XOR, AST_BINARY_BIT_OR,
    AST_BINARY_LOGICAL_AND, AST_BINARY_LOGICAL_OR
} AstBinaryOp;

typedef enum AstParamKind { AST_PARAM_SCALAR, AST_PARAM_ARRAY } AstParamKind;
typedef enum AstMmioAddressKind {
    AST_MMIO_INTEGER_ADDRESS, AST_MMIO_NAME_ADDRESS
} AstMmioAddressKind;

/* 列表单元独立于节点，避免给节点附加只能用于某个列表的 next 字段。
 * head/tail 支持 O(1) 追加；count 不包含空指针，空列表是合法对象。
 */
typedef struct AstNodeListItem {
    AstNode *node;
    struct AstNodeListItem *next;
} AstNodeListItem;

struct AstNodeList {
    AstNodeListItem *head;
    AstNodeListItem *tail;
    size_t count;
};

AstNodeList *ast_node_list_new(AstContext *context);
bool ast_node_list_append(AstContext *context, AstNodeList *list, AstNode *node);

/* ============================================================================
 * 第五部分：具体节点
 * ============================================================================
 * 名称和整数字面量文本借用同一上下文中的字符串，不借用 Flex 的 yytext。
 * 子节点和列表也必须属于同一上下文；构造后不得形成环。
 */
typedef struct AstTranslationUnit {
    AstNode base;
    AstNodeList *declarations;
} AstTranslationUnit;

typedef struct AstVarDecl {
    AstNode base;
    AstTypeSpec type;
    const char *name;
} AstVarDecl;

typedef struct AstIntegerExpr {
    AstNode base;
    AstIntegerLexeme lexeme;
} AstIntegerExpr;

typedef struct AstArrayDecl {
    AstNode base;
    AstTypeSpec type;
    const char *name;
    AstIntegerExpr *length;
} AstArrayDecl;

typedef struct AstParamDecl {
    AstNode base;
    AstTypeSpec type;
    const char *name;
    AstParamKind parameter_kind;
    AstIntegerExpr *length; /* 标量形参为 NULL；数组形参保留原始长度节点。 */
} AstParamDecl;

typedef struct AstCompoundStmt {
    AstNode base;
    AstNodeList *declarations;
    AstNodeList *statements;
} AstCompoundStmt;

typedef struct AstFunctionDecl {
    AstNode base;
    AstTypeSpec return_type;
    const char *name;
    AstNodeList *parameters;
} AstFunctionDecl;

typedef struct AstFunctionDef {
    AstNode base;
    AstTypeSpec return_type;
    const char *name;
    AstNodeList *parameters;
    AstCompoundStmt *body;
} AstFunctionDef;

typedef struct AstExprStmt { AstNode base; AstNode *expression; } AstExprStmt;
typedef struct AstAssignStmt {
    AstNode base;
    AstNode *target;
    AstNode *value;
} AstAssignStmt;
typedef struct AstIfStmt {
    AstNode base;
    AstNode *condition;
    AstNode *then_branch;
    AstNode *else_branch; /* 没有 else 时为 NULL。 */
} AstIfStmt;
typedef struct AstWhileStmt {
    AstNode base;
    AstNode *condition;
    AstNode *body;
} AstWhileStmt;
typedef struct AstReturnStmt {
    AstNode base;
    AstNode *expression; /* return; 对应 NULL，此处不检查外围函数返回类型。 */
} AstReturnStmt;

typedef struct AstNameExpr { AstNode base; const char *name; } AstNameExpr;
typedef struct AstParenExpr { AstNode base; AstNode *expression; } AstParenExpr;
typedef struct AstUnaryExpr {
    AstNode base;
    AstUnaryOp operation;
    AstNode *operand;
} AstUnaryExpr;
typedef struct AstBinaryExpr {
    AstNode base;
    AstBinaryOp operation;
    AstNode *left;
    AstNode *right;
} AstBinaryExpr;
typedef struct AstArraySubscriptExpr {
    AstNode base;
    const char *name; /* 当前文法的下标基对象只能是名称，不是任意表达式。 */
    AstNode *index;
} AstArraySubscriptExpr;
typedef struct AstCallExpr {
    AstNode base;
    const char *name;
    AstNodeList *arguments;
} AstCallExpr;

/* $ 地址也是可观察的树节点，但不意味着源语言具有一般指针类型。
 * 名称地址不在语法阶段区分预定义端口与动态 int 变量。
 */
struct AstMmioAddress {
    AstNode base;
    AstMmioAddressKind address_kind;
    union {
        AstIntegerExpr *integer;
        const char *name;
    } value;
};
typedef struct AstMmioReadExpr {
    AstNode base;
    AstMmioAddress *address;
} AstMmioReadExpr;
typedef struct AstMmioLocation {
    AstNode base;
    AstMmioAddress *address;
} AstMmioLocation;

/* ============================================================================
 * 第六部分：节点构造与生命周期接口
 * ============================================================================
 * 构造函数完整初始化节点，只检查必要字段和结构约束，不实施静态语义。
 * 失败返回 NULL 并设置 context->failed，调用者应中止解析。
 * 构造翻译单元不会隐式修改 root：根节点由 parser 成功归约时显式登记。
 */
AstTranslationUnit *ast_make_translation_unit(AstContext *context, AstNodeList *declarations, SourceSpan span);
AstVarDecl *ast_make_var_decl(AstContext *context, AstTypeSpec type, const char *name, SourceSpan span);
AstArrayDecl *ast_make_array_decl(AstContext *context, AstTypeSpec type, const char *name,
                                  AstIntegerExpr *length, SourceSpan span);
AstParamDecl *ast_make_param_decl(AstContext *context, AstTypeSpec type, const char *name,
                                  AstParamKind kind, AstIntegerExpr *length, SourceSpan span);
AstFunctionDecl *ast_make_function_decl(AstContext *context, AstTypeSpec return_type,
                                        const char *name, AstNodeList *parameters, SourceSpan span);
AstFunctionDef *ast_make_function_def(AstContext *context, AstTypeSpec return_type,
                                      const char *name, AstNodeList *parameters,
                                      AstCompoundStmt *body, SourceSpan span);
AstCompoundStmt *ast_make_compound_stmt(AstContext *context, AstNodeList *declarations,
                                        AstNodeList *statements, SourceSpan span);
AstNode *ast_make_empty_stmt(AstContext *context, SourceSpan span);
AstExprStmt *ast_make_expr_stmt(AstContext *context, AstNode *expression, SourceSpan span);
AstAssignStmt *ast_make_assign_stmt(AstContext *context, AstNode *target, AstNode *value, SourceSpan span);
AstIfStmt *ast_make_if_stmt(AstContext *context, AstNode *condition, AstNode *then_branch,
                            AstNode *else_branch, SourceSpan span);
AstWhileStmt *ast_make_while_stmt(AstContext *context, AstNode *condition, AstNode *body, SourceSpan span);
AstNode *ast_make_break_stmt(AstContext *context, SourceSpan span);
AstNode *ast_make_continue_stmt(AstContext *context, SourceSpan span);
AstReturnStmt *ast_make_return_stmt(AstContext *context, AstNode *expression, SourceSpan span);
AstIntegerExpr *ast_make_integer_expr(AstContext *context, const char *text, AstIntegerBase base,
                                      uint64_t magnitude, bool overflow, SourceSpan span);
AstNameExpr *ast_make_name_expr(AstContext *context, const char *name, SourceSpan span);
AstParenExpr *ast_make_paren_expr(AstContext *context, AstNode *expression, SourceSpan span);
AstUnaryExpr *ast_make_unary_expr(AstContext *context, AstUnaryOp operation, AstNode *operand, SourceSpan span);
AstBinaryExpr *ast_make_binary_expr(AstContext *context, AstBinaryOp operation,
                                    AstNode *left, AstNode *right, SourceSpan span);
AstArraySubscriptExpr *ast_make_array_subscript_expr(AstContext *context, const char *name,
                                                    AstNode *index, SourceSpan span);
AstCallExpr *ast_make_call_expr(AstContext *context, const char *name, AstNodeList *arguments, SourceSpan span);
AstMmioAddress *ast_make_mmio_integer_address(AstContext *context, AstIntegerExpr *integer, SourceSpan span);
AstMmioAddress *ast_make_mmio_name_address(AstContext *context, const char *name, SourceSpan span);
AstMmioReadExpr *ast_make_mmio_read_expr(AstContext *context, AstMmioAddress *address, SourceSpan span);
AstMmioLocation *ast_make_mmio_location(AstContext *context, AstMmioAddress *address, SourceSpan span);

/* Bison 丢弃符号时的兼容接口：不递归释放、不清除 root，由 arena 统一回收。
 * Bison 成功接受输入时也会清理起始符号，因此不能在这里销毁成功的树。
 */
void ast_discard_node(AstContext *context, AstNode *node);
void ast_discard_list(AstContext *context, AstNodeList *list);

/* 返回稳定的节点/类型/运算符名称；无效枚举值返回 NULL。 */
const char *ast_node_kind_name(AstNodeKind kind);
const char *ast_type_spec_name(AstTypeSpec type);
const char *ast_unary_op_name(AstUnaryOp operation);
const char *ast_binary_op_name(AstBinaryOp operation);

#endif /* MINIC_AST_H */
