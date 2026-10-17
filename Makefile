# ============================================================
# MiniC 构建入口
#
# 使用 MSYS2 GNU Make 4.3 及以上版本；从项目根目录执行。
# Make 负责生成、编译、链接和测试依赖，PowerShell 只辅助检查 CLI/Graphviz。
# ============================================================
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

ifeq ($(filter grouped-target,$(.FEATURES)),)
$(error 需要 GNU Make 4.3 或以上版本，以正确处理 Bison 的成组输出)
endif

# ---------- 工具与配置 ----------
# 工具路径可在命令行覆盖，例如 make MSYS_ROOT=D:/msys64。
MSYS_ROOT ?= C:/msys64
SHELL := $(MSYS_ROOT)/usr/bin/sh.exe
# 当前 MSYS2 根目录可能映射为 /；去掉尾斜杠，避免拼成 UNC 形式的 //usr。
MSYS_POSIX_ROOT := $(patsubst %/,%,$(shell "$(MSYS_ROOT)/usr/bin/cygpath.exe" -u "$(MSYS_ROOT)"))
export PATH := $(MSYS_POSIX_ROOT)/ucrt64/bin:$(MSYS_POSIX_ROOT)/usr/bin:$(PATH)

# GNU Make 内置 CC=cc；只有未显式配置编译器时才改用 UCRT64 GCC。
ifneq ($(filter default undefined,$(origin CC)),)
CC := $(MSYS_ROOT)/ucrt64/bin/gcc.exe
endif
BISON ?= $(MSYS_ROOT)/usr/bin/bison.exe
FLEX ?= $(MSYS_ROOT)/usr/bin/flex.exe
POWERSHELL ?= pwsh
# 留空时由验证脚本从 PATH 或安装登记定位 Graphviz。
DOT ?=

CONFIG ?= debug
ifeq ($(filter $(CONFIG),debug release),)
$(error CONFIG 只允许 debug 或 release)
endif
ifneq ($(words $(CONFIG)),1)
$(error CONFIG 必须是单个配置名称)
endif

BASE_CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -Werror
debug_CFLAGS ?= -O0 -g3
release_CFLAGS ?= -O2 -DNDEBUG
CPPFLAGS ?=
CFLAGS ?=
LDFLAGS ?=
LDLIBS ?=

GENERATED_DIR := build/generated
PARSER_SOURCE := $(GENERATED_DIR)/minic.tab.c
PARSER_HEADER := $(GENERATED_DIR)/minic.tab.h
LEXER_SOURCE := $(GENERATED_DIR)/lex.yy.c
INCLUDE_FLAGS := -Iinclude -I$(GENERATED_DIR) -Isrc/ast

# 只列出已实现模块；minic_full_cli.c 保留后续阶段代码，不参与构建。
CORE_SOURCES := src/ast/ast_context.c src/ast/ast.c src/ast/ast_walk.c \
                src/ast/ast_print.c src/ast/ast_dot.c src/lexer/lexer.c \
                src/parser/parser.c src/semantic/semantic.c src/semantic/name_resolution.c \
                src/semantic/type_check.c src/semantic/flow_check.c \
                src/semantic/mmio_check.c src/semantic/semantic_print.c
LEXER_SUPPORT_SOURCES := src/ast/ast_context.c src/lexer/lexer.c
ALL_DEPENDENCIES :=

# ---------- 生成文件 ----------
# 成组目标保证并行构建或任一输出缺失时，Bison 只执行一次。
$(PARSER_SOURCE) $(PARSER_HEADER) &: grammar/minic.y Makefile | $(GENERATED_DIR)
	"$(BISON)" -Wall -Werror --defines=$(PARSER_HEADER) -o $(PARSER_SOURCE) "$<"

# Flex 只在词法规则变化时重新生成；头文件变化由对象的 .d 文件跟踪。
$(LEXER_SOURCE): grammar/minic.l Makefile | $(GENERATED_DIR) $(PARSER_HEADER)
	"$(FLEX)" -o "$@" "$<"

$(GENERATED_DIR) bin build/ast_tests:
	mkdir -p "$@"

# ---------- 各配置的编译、链接规则 ----------
# 一次登记 Debug/Release 两套目标，使 make -j test 共用同一张依赖图，
# 不通过递归 Make 重复生成或争抢同一个对象文件。
define CONFIG_RULES
CORE_OBJECTS_$(1) := $(addprefix build/ast/$(1)/obj/,$(CORE_SOURCES:.c=.o)) \
                    build/ast/$(1)/obj/generated/minic.tab.o \
                    build/ast/$(1)/obj/generated/lex.yy.o
LEXER_OBJECTS_$(1) := $(addprefix build/ast/$(1)/obj/,$(LEXER_SUPPORT_SOURCES:.c=.o)) \
                     build/ast/$(1)/obj/generated/lex.yy.o
CLI_$(1) := build/ast/$(1)/minic.exe
AST_TEST_$(1) := build/ast/$(1)/test_ast.exe
LEXER_TEST_$(1) := build/ast/$(1)/test_lexer.exe
SEMANTIC_TEST_$(1) := build/ast/$(1)/test_semantic.exe
HEADER_CHECK_$(1) := build/ast/$(1)/obj/lexer_header_order.o

build/ast/$(1)/obj/%.o: %.c Makefile | $(PARSER_HEADER)
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

# 仅为 Bison 生成代码关闭 GCC 16 的 yynerrs 未读取警告。
build/ast/$(1)/obj/generated/minic.tab.o: $(PARSER_SOURCE) $(PARSER_HEADER) Makefile
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -Wno-unused-but-set-variable -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

build/ast/$(1)/obj/generated/lex.yy.o: $(LEXER_SOURCE) $(PARSER_HEADER) Makefile
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

# 验证先包含 Bison 头文件、再包含 lexer.h 的相反包含顺序；此对象不链接。
$$(HEADER_CHECK_$(1)): src/lexer/lexer.c $(PARSER_HEADER) Makefile
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -include $(PARSER_HEADER) -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

$$(CLI_$(1)): $$(CORE_OBJECTS_$(1)) build/ast/$(1)/obj/src/driver/minic_main.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(AST_TEST_$(1)): $$(CORE_OBJECTS_$(1)) build/ast/$(1)/obj/tests/ast/test_ast.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(LEXER_TEST_$(1)): $$(LEXER_OBJECTS_$(1)) build/ast/$(1)/obj/tests/lexer/test_lexer.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(SEMANTIC_TEST_$(1)): $$(CORE_OBJECTS_$(1)) build/ast/$(1)/obj/tests/semantic/test_semantic.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

ALL_DEPENDENCIES += $$(CORE_OBJECTS_$(1):.o=.d) \
                    build/ast/$(1)/obj/src/driver/minic_main.d \
                    build/ast/$(1)/obj/tests/ast/test_ast.d \
                    build/ast/$(1)/obj/tests/lexer/test_lexer.d \
                    build/ast/$(1)/obj/tests/semantic/test_semantic.d \
                    $$(HEADER_CHECK_$(1):.o=.d)
endef
$(foreach configuration,debug release,$(eval $(call CONFIG_RULES,$(configuration))))

# ---------- 用户入口 ----------
.PHONY: all debug release build-tests publish-debug publish-release \
        test test-ast test-lexer test-semantic test-cli clean help

all: publish-$(CONFIG)
debug: publish-debug
release: publish-release
build-tests: $(AST_TEST_$(CONFIG)) $(LEXER_TEST_$(CONFIG)) $(SEMANTIC_TEST_$(CONFIG)) $(HEADER_CHECK_$(CONFIG))

# 各配置保留独立 CLI。兼容路径 bin/minic.exe 按请求的配置同步，
# 不能单靠时间戳判断，否则 Release -> Debug 切换可能保留错误版本。
publish-debug: $(CLI_debug) | bin
	@configuration=; if test -f bin/.minic-config; then read -r configuration < bin/.minic-config; fi; \
	    if test "$$configuration" != debug || test ! -f bin/minic.exe || test "$<" -nt bin/minic.exe; then \
	        cp "$<" bin/minic.exe && printf '%s\n' debug > bin/.minic-config; fi
publish-release: $(CLI_release) | bin
	@configuration=; if test -f bin/.minic-config; then read -r configuration < bin/.minic-config; fi; \
	    if test "$$configuration" != release || test ! -f bin/minic.exe || test "$<" -nt bin/minic.exe; then \
	        cp "$<" bin/minic.exe && printf '%s\n' release > bin/.minic-config; fi

test: test-cli test-lexer test-semantic

# AST 用例会写同一组预览文件，因此两个配置依次运行；编译仍可并行。
test-ast: $(AST_TEST_debug) $(AST_TEST_release) | build/ast_tests
	"$(AST_TEST_debug)"
	"$(AST_TEST_release)"

test-lexer: $(LEXER_TEST_debug) $(LEXER_TEST_release) $(HEADER_CHECK_debug) $(HEADER_CHECK_release)
	"$(LEXER_TEST_debug)"
	"$(LEXER_TEST_release)"

test-semantic: $(SEMANTIC_TEST_debug) $(SEMANTIC_TEST_release)
	"$(SEMANTIC_TEST_debug)"
	"$(SEMANTIC_TEST_release)"

test-cli: test-ast $(CLI_debug) $(CLI_release)
	"$(POWERSHELL)" -NoProfile -File tests/check_ast_cli.ps1 -CliPath "$(CLI_debug)" -GraphvizDotPath "$(DOT)"
	"$(POWERSHELL)" -NoProfile -File tests/check_ast_cli.ps1 -CliPath "$(CLI_release)" -GraphvizDotPath "$(DOT)"
	"$(POWERSHELL)" -NoProfile -File tests/check_semantic_cli.ps1 -CliPath "$(CLI_debug)"
	"$(POWERSHELL)" -NoProfile -File tests/check_semantic_cli.ps1 -CliPath "$(CLI_release)"

# 只清理已知生成目录，不删除 build、bin 本身或手写文件。
clean:
	@test -f grammar/minic.y && test -f src/driver/minic_main.c
	rm -rf -- build/generated build/ast/debug build/ast/release build/ast_tests build/lexer_tests
	rm -f -- bin/minic.exe bin/.minic-config

help:
	@printf '%s\n' 'make [-j]                 Debug CLI -> bin/minic.exe' \
	    'make release             Release CLI -> bin/minic.exe' \
	    'make CONFIG=release      Select a build configuration' \
	    'make build-tests         Build tests for CONFIG (do not run)' \
	    'make [-j] test           Debug/Release frontend, semantics, CLI and Graphviz' \
	    'make test-ast            Debug/Release AST tests' \
	    'make test-lexer          Debug/Release lexer tests and header checks' \
	    'make test-semantic       Debug/Release static semantic tests' \
	    'make clean               Remove generated build/test artifacts' \
	    'Override: MSYS_ROOT CC BISON FLEX POWERSHELL DOT CPPFLAGS CFLAGS LDFLAGS LDLIBS'

-include $(sort $(ALL_DEPENDENCIES))
