/** MiniC 类型/转换旁表与控制流摘要输出。 */
#ifndef MINIC_TYPE_PRINT_H
#define MINIC_TYPE_PRINT_H
#include "type_check.h"
bool type_annotations_print(FILE *stream, const StaticAnalysisContext *context);
bool flow_summaries_print(FILE *stream, const StaticAnalysisContext *context);
#endif
