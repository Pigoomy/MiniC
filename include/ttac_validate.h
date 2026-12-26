/**
 * MiniC TTAC 静态语义与合法性验证接口（TTAC v0.27 第 14 章）
 *
 * 覆盖 TV-NAME、TV-TYPE、TV-ADDR、TV-CFG、TV-CALL、TV-INIT、TV-NORM、TV-EFFECT
 * 全套规则，支持 MiniC 规范化输出模式、MiniC 优化后模式与通用 TTAC 模式。
 * 验证器只读检查内存结构，不取得所有权，也不对非法模块执行隐式修补。
 */
#ifndef MINIC_TTAC_VALIDATE_H
#define MINIC_TTAC_VALIDATE_H

#include "ttac.h"

typedef enum TtacValidationCode {
    TTAC_VALID_OK = 0,
    TTAC_INVALID_STRUCTURE,
    /* 14.2 名称、定义与局部对象 */
    TTAC_TV_NAME_01,
    TTAC_TV_NAME_02,
    TTAC_TV_NAME_03,
    TTAC_TV_NAME_04,
    /* 14.3 类型、操作码、转换与常量 */
    TTAC_TV_TYPE_01,
    TTAC_TV_TYPE_02,
    TTAC_TV_TYPE_03,
    TTAC_TV_TYPE_04,
    /* 14.4 地址与数组 */
    TTAC_TV_ADDR_01,
    TTAC_TV_ADDR_02,
    /* 14.5 基本块、控制流与返回 */
    TTAC_TV_CFG_01,
    TTAC_TV_CFG_02,
    TTAC_TV_CFG_03,
    /* 14.6 调用、参数与特殊函数 */
    TTAC_TV_CALL_01,
    TTAC_TV_CALL_02,
    TTAC_TV_CALL_03,
    TTAC_TV_CALL_04,
    /* 14.7 全局初始化器与验证模式 */
    TTAC_TV_INIT_01,
    TTAC_TV_INIT_02,
    TTAC_TV_INIT_03,
    TTAC_TV_INIT_04,
    /* 14.8 MiniC 规范化 lowering 边界 */
    TTAC_TV_NORM_01,
    TTAC_TV_NORM_02,
    TTAC_TV_NORM_03,
    TTAC_TV_NORM_04,
    /* 14.9 volatile 访问、可观察事件与顺序 */
    TTAC_TV_EFFECT_01,
    TTAC_TV_EFFECT_02,
    TTAC_TV_EFFECT_03
} TtacValidationCode;

typedef struct TtacValidationResult {
    TtacValidationCode code;
    const char *rule;
    const char *message;
    const char *function_name;
    const char *block_label;
    const char *subject_name;
} TtacValidationResult;

const char *ttac_validation_code_text(TtacValidationCode code);

bool ttac_module_validate_mode(const TtacModule *module,
                               TtacValidationMode mode,
                               TtacValidationResult *result);

bool ttac_module_validate(const TtacContext *context,
                          TtacValidationResult *result);

#endif /* MINIC_TTAC_VALIDATE_H */
