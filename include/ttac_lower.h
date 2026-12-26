/**
 * MiniC AST -> 规范化 TTAC 降低（Lowering）接口
 *
 * 输入必须是通过完整必做静态语义分析（名称解析、类型检查、流检查与 MMIO 检查）
 * 且无诊断错误的翻译单元。降低过程严格只读访问 AST 与语义旁表，不改写前端节点。
 */
#ifndef MINIC_TTAC_LOWER_H
#define MINIC_TTAC_LOWER_H

#include "ttac.h"

/**
 * ttac_lower_translation_unit: 将已验证的 MiniC 翻译单元降低为规范化 TTAC 模块
 *
 * @param context      已绑定 ast、names、analysis 的 TTAC 上下文
 * @param module_name  模块头名称（例如 "minic"；为 NULL 时默认使用 "minic"）
 * @return 成功生成模块且无资源失败时返回 true
 */
bool ttac_lower_translation_unit(TtacContext *context, const char *module_name);

#endif /* MINIC_TTAC_LOWER_H */
