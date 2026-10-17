/**
 * MiniC AST 基础上下文实现
 *
 * 本文件实现词法阶段所需的源文件表和 arena，不构造 AST 结点。
 * 所有状态均属于调用者提供的上下文，不使用可变的全局变量。
 *
 * 内存所有权：
 *   - 源文件表分别拥有文件名副本和指针数组；
 *   - arena 拥有分配块，块中的文本或未来 AST 结点不单独释放；
 *   - 扩容仅替换指针数组或增加新块，不移动已交给调用者的文本。
 */

#include "ast.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * 第一部分：源文件表
 * ============================================================================ */

void source_file_table_init(SourceFileTable *table)
{
    assert(table != NULL);
    table->names = NULL;
    table->count = 0;
    table->capacity = 0;
}

void source_file_table_destroy(SourceFileTable *table)
{
    size_t index;

    if (table == NULL) {
        return;
    }
    for (index = 0; index < table->count; index++) {
        free(table->names[index]);
    }
    free(table->names);
    source_file_table_init(table);
}

/**
 * source_file_reserve: 为一个新文件名预留指针槽
 *
 * 指针数组按倍数增长，先检查编号上限、元素数量和字节乘法，避免溢出。
 * realloc 失败时保留原数组，因此不影响此前注册的文件。
 */
static bool source_file_reserve(SourceFileTable *table)
{
    size_t capacity;
    char **names;

    if (table->count >= UINT32_MAX) {
        return false;
    }
    if (table->count < table->capacity) {
        return true;
    }
    if (table->capacity == 0) {
        capacity = 8;
    } else if (table->capacity > SIZE_MAX / 2) {
        return false;
    } else {
        capacity = table->capacity * 2;
    }
    if (capacity > UINT32_MAX) {
        capacity = UINT32_MAX;
    }
    if (capacity > SIZE_MAX / sizeof(*names)) {
        return false;
    }
    names = realloc(table->names, capacity * sizeof(*names));
    if (names == NULL) {
        return false;
    }
    table->names = names;
    table->capacity = capacity;
    return true;
}

SourceFileId source_file_add(SourceFileTable *table, const char *name)
{
    size_t length;
    char *copy;

    if (table == NULL || name == NULL) {
        return 0;
    }
    length = strlen(name);
    if (length == SIZE_MAX) {
        return 0;
    }
    copy = malloc(length + 1);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, name, length + 1);
    if (!source_file_reserve(table)) {
        free(copy);
        return 0;
    }
    table->names[table->count++] = copy;
    return (SourceFileId)table->count;
}

const char *source_file_name(const SourceFileTable *table, SourceFileId file)
{
    if (table == NULL || file == 0 || (size_t)file > table->count) {
        return NULL;
    }
    return table->names[file - 1];
}

/* ============================================================================
 * 第二部分：arena 分配块
 * ============================================================================
 * _Alignas 显式保证柔性数组 data 的起点满足 max_align_t 对齐。
 * 每次分配还会补齐 used，使块内所有返回地址都满足相同的对齐要求。
 */
struct AstArenaBlock {
    AstArenaBlock *next;
    size_t used;
    size_t capacity;
    _Alignas(max_align_t) unsigned char data[];
};

enum { AST_DEFAULT_ARENA_BLOCK_SIZE = 4096 };

bool ast_context_init(AstContext *context, size_t arena_block_size)
{
    if (context == NULL) {
        return false;
    }
    source_file_table_init(&context->source_files);
    context->root = NULL;
    context->failed = false;
    context->arena_blocks = NULL;
    context->arena_block_size = arena_block_size == 0
        ? AST_DEFAULT_ARENA_BLOCK_SIZE : arena_block_size;
    return true;
}

void ast_context_destroy(AstContext *context)
{
    AstArenaBlock *block;

    if (context == NULL) {
        return;
    }
    block = context->arena_blocks;
    while (block != NULL) {
        AstArenaBlock *next = block->next;
        free(block);
        block = next;
    }
    source_file_table_destroy(&context->source_files);
    context->arena_blocks = NULL;
    context->arena_block_size = 0;
    context->root = NULL;
    context->failed = false;
}

void *ast_context_alloc(AstContext *context, size_t size)
{
    AstArenaBlock *block;
    size_t capacity;

    if (context == NULL || context->failed) {
        return NULL;
    }
    if (size == 0) {
        size = 1;
    }
    block = context->arena_blocks;
    if (block != NULL) {
        const size_t alignment = _Alignof(max_align_t);
        const size_t remainder = block->used % alignment;
        const size_t padding = remainder == 0 ? 0 : alignment - remainder;
        const size_t available = block->capacity - block->used;

        /* 先比较再相减，避免 used + padding + size 的中间结果溢出。 */
        if (padding <= available && size <= available - padding) {
            void *result = block->data + block->used + padding;
            block->used += padding + size;
            return result;
        }
    }
    capacity = context->arena_block_size;
    if (capacity < size) {
        capacity = size;
    }
    if (capacity > SIZE_MAX - sizeof(*block)) {
        context->failed = true;
        return NULL;
    }
    block = malloc(sizeof(*block) + capacity);
    if (block == NULL) {
        context->failed = true;
        return NULL;
    }
    block->next = context->arena_blocks;
    block->used = size;
    block->capacity = capacity;
    context->arena_blocks = block;
    return block->data;
}

const char *ast_context_strdup(AstContext *context, const char *text)
{
    size_t length;
    char *copy;

    if (context == NULL) {
        return NULL;
    }
    if (text == NULL) {
        context->failed = true;
        return NULL;
    }
    length = strlen(text);
    if (length == SIZE_MAX) {
        context->failed = true;
        return NULL;
    }
    copy = ast_context_alloc(context, length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length + 1);
    }
    return copy;
}
