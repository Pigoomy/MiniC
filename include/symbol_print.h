/** MiniC 符号与绑定的稳定文本输出，不输出宿主内存地址。 */
#ifndef MINIC_SYMBOL_PRINT_H
#define MINIC_SYMBOL_PRINT_H
#include "name_resolution.h"
bool symbol_print(FILE *stream, const AstContext *ast, const NameResolutionContext *context);
bool binding_print(FILE *stream, const NameResolutionContext *context);
#endif
