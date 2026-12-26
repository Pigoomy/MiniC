# ============================================================
# MiniC 构建入口（同时兼容 Windows MSYS2 与 WSL / Linux GNU Make 4.3+）
#
# Windows MSYS2 产物位于 build/ast/{debug,release} 并同步至 bin/minic.exe；
# WSL / Linux  产物位于 build/wsl/{debug,release} 并同步至 bin/minic，
# 两侧对象文件与可执行文件互不覆盖，可在同一工作区无缝切换验证。
# ============================================================
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

ifeq ($(filter grouped-target,$(.FEATURES)),)
$(error 需要 GNU Make 4.3 或以上版本，以正确处理 Bison 的成组输出)
endif

# ---------- 宿主平台识别与工具链配置 ----------
ifeq ($(OS),Windows_NT)
HOST_IS_WINDOWS := 1
else ifneq ($(findstring NT,$(shell uname -s 2>/dev/null)),)
HOST_IS_WINDOWS := 1
else
HOST_IS_WINDOWS := 0
endif

ifeq ($(HOST_IS_WINDOWS),1)
MSYS_ROOT ?= C:/msys64
SHELL := $(MSYS_ROOT)/usr/bin/sh.exe
MSYS_POSIX_ROOT := $(patsubst %/,%,$(shell "$(MSYS_ROOT)/usr/bin/cygpath.exe" -u "$(MSYS_ROOT)"))
export PATH := $(MSYS_POSIX_ROOT)/ucrt64/bin:$(MSYS_POSIX_ROOT)/usr/bin:$(PATH)

ifneq ($(filter default undefined,$(origin CC)),)
CC := $(MSYS_ROOT)/ucrt64/bin/gcc.exe
endif
BISON ?= $(MSYS_ROOT)/usr/bin/bison.exe
FLEX ?= $(MSYS_ROOT)/usr/bin/flex.exe
POWERSHELL ?= pwsh
BUILD_ROOT := build/ast
EXEEXT := .exe
PUBLISH_BIN := bin/minic.exe
PUBLISH_STAMP := bin/.minic-config
else
SHELL := /bin/sh
ifneq ($(filter default undefined,$(origin CC)),)
CC := gcc
endif
BISON ?= bison
FLEX ?= flex
BUILD_ROOT := build/wsl
EXEEXT :=
PUBLISH_BIN := bin/minic
PUBLISH_STAMP := bin/.minic-wsl-config
endif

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

CORE_SOURCES := src/ast/ast_context.c src/ast/ast.c src/ast/ast_walk.c \
                src/ast/ast_print.c src/ast/ast_dot.c src/lexer/lexer.c \
                src/parser/parser.c src/semantic/semantic.c src/semantic/name_resolution.c \
                src/semantic/type_check.c src/semantic/flow_check.c \
                src/semantic/mmio_check.c src/semantic/semantic_print.c \
                src/ttac/ttac.c src/ttac/ttac_validate.c \
                src/ttac/ttac_lower.c src/ttac/ttac_opt.c \
                src/codegen/minisys_codegen.c src/codegen/minisys_image.c \
                src/assembler/assembler.c src/linker/linker.c
LEXER_SUPPORT_SOURCES := src/ast/ast_context.c src/lexer/lexer.c
ALL_DEPENDENCIES :=

# ---------- 生成文件 ----------
$(PARSER_SOURCE) $(PARSER_HEADER) &: grammar/minic.y Makefile | $(GENERATED_DIR)
	"$(BISON)" -Wall -Werror --defines=$(PARSER_HEADER) -o $(PARSER_SOURCE) "$<"

$(LEXER_SOURCE): grammar/minic.l Makefile | $(GENERATED_DIR) $(PARSER_HEADER)
	"$(FLEX)" -o "$@" "$<"

$(GENERATED_DIR) bin build/ast_tests:
	mkdir -p "$@"

# ---------- 各配置的编译、链接规则 ----------
define CONFIG_RULES
CORE_OBJECTS_$(1) := $(addprefix $(BUILD_ROOT)/$(1)/obj/,$(CORE_SOURCES:.c=.o)) \
                    $(BUILD_ROOT)/$(1)/obj/generated/minic.tab.o \
                    $(BUILD_ROOT)/$(1)/obj/generated/lex.yy.o
LEXER_OBJECTS_$(1) := $(addprefix $(BUILD_ROOT)/$(1)/obj/,$(LEXER_SUPPORT_SOURCES:.c=.o)) \
                     $(BUILD_ROOT)/$(1)/obj/generated/lex.yy.o
CLI_$(1) := $(BUILD_ROOT)/$(1)/minic$(EXEEXT)
AST_TEST_$(1) := $(BUILD_ROOT)/$(1)/test_ast$(EXEEXT)
LEXER_TEST_$(1) := $(BUILD_ROOT)/$(1)/test_lexer$(EXEEXT)
SEMANTIC_TEST_$(1) := $(BUILD_ROOT)/$(1)/test_semantic$(EXEEXT)
TTAC_TEST_$(1) := $(BUILD_ROOT)/$(1)/test_ttac$(EXEEXT)
BACKEND_TEST_$(1) := $(BUILD_ROOT)/$(1)/test_codegen_asm_link$(EXEEXT)
HEADER_CHECK_$(1) := $(BUILD_ROOT)/$(1)/obj/lexer_header_order.o

$(BUILD_ROOT)/$(1)/obj/%.o: %.c Makefile | $(PARSER_HEADER)
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

$(BUILD_ROOT)/$(1)/obj/generated/minic.tab.o: $(PARSER_SOURCE) $(PARSER_HEADER) Makefile
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -Wno-unused-but-set-variable -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

$(BUILD_ROOT)/$(1)/obj/generated/lex.yy.o: $(LEXER_SOURCE) $(PARSER_HEADER) Makefile
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

$$(HEADER_CHECK_$(1)): src/lexer/lexer.c $(PARSER_HEADER) Makefile
	@mkdir -p "$$(@D)"
	"$(CC)" $(CPPFLAGS) $(INCLUDE_FLAGS) $(BASE_CFLAGS) $(CFLAGS) $($(1)_CFLAGS) -include $(PARSER_HEADER) -MMD -MP -MF "$$(@:.o=.d)" -MQ "$$@" -c "$$<" -o "$$@"

$$(CLI_$(1)): $$(CORE_OBJECTS_$(1)) $(BUILD_ROOT)/$(1)/obj/src/driver/minic_main.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(AST_TEST_$(1)): $$(CORE_OBJECTS_$(1)) $(BUILD_ROOT)/$(1)/obj/tests/ast/test_ast.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(LEXER_TEST_$(1)): $$(LEXER_OBJECTS_$(1)) $(BUILD_ROOT)/$(1)/obj/tests/lexer/test_lexer.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(SEMANTIC_TEST_$(1)): $$(CORE_OBJECTS_$(1)) $(BUILD_ROOT)/$(1)/obj/tests/semantic/test_semantic.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(TTAC_TEST_$(1)): $$(CORE_OBJECTS_$(1)) $(BUILD_ROOT)/$(1)/obj/tests/ttac/test_ttac.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

$$(BACKEND_TEST_$(1)): $$(CORE_OBJECTS_$(1)) $(BUILD_ROOT)/$(1)/obj/tests/codegen/test_codegen_asm_link.o Makefile
	"$(CC)" $(LDFLAGS) $$(filter %.o,$$^) $(LDLIBS) -o "$$@"

ALL_DEPENDENCIES += $$(CORE_OBJECTS_$(1):.o=.d) \
                    $(BUILD_ROOT)/$(1)/obj/src/driver/minic_main.d \
                    $(BUILD_ROOT)/$(1)/obj/tests/ast/test_ast.d \
                    $(BUILD_ROOT)/$(1)/obj/tests/lexer/test_lexer.d \
                    $(BUILD_ROOT)/$(1)/obj/tests/semantic/test_semantic.d \
                    $(BUILD_ROOT)/$(1)/obj/tests/ttac/test_ttac.d \
                    $(BUILD_ROOT)/$(1)/obj/tests/codegen/test_codegen_asm_link.d \
                    $$(HEADER_CHECK_$(1):.o=.d)
endef
$(foreach configuration,debug release,$(eval $(call CONFIG_RULES,$(configuration))))

# ---------- 用户入口 ----------
.PHONY: all debug release build-tests publish-debug publish-release \
        test test-ast test-lexer test-semantic test-ttac test-backend test-cli clean help

all: publish-$(CONFIG)
debug: publish-debug
release: publish-release
build-tests: $(AST_TEST_$(CONFIG)) $(LEXER_TEST_$(CONFIG)) $(SEMANTIC_TEST_$(CONFIG)) \
             $(TTAC_TEST_$(CONFIG)) $(BACKEND_TEST_$(CONFIG)) $(HEADER_CHECK_$(CONFIG))

publish-debug: $(CLI_debug) | bin
	@configuration=; if test -f "$(PUBLISH_STAMP)"; then read -r configuration < "$(PUBLISH_STAMP)"; fi; \
	    if test "$$configuration" != debug || test ! -f "$(PUBLISH_BIN)" || test "$<" -nt "$(PUBLISH_BIN)"; then \
	        cp "$<" "$(PUBLISH_BIN)" && printf '%s\n' debug > "$(PUBLISH_STAMP)"; fi
publish-release: $(CLI_release) | bin
	@configuration=; if test -f "$(PUBLISH_STAMP)"; then read -r configuration < "$(PUBLISH_STAMP)"; fi; \
	    if test "$$configuration" != release || test ! -f "$(PUBLISH_BIN)" || test "$<" -nt "$(PUBLISH_BIN)"; then \
	        cp "$<" "$(PUBLISH_BIN)" && printf '%s\n' release > "$(PUBLISH_STAMP)"; fi

test: test-cli test-lexer test-semantic test-ttac test-backend

test-ast: $(AST_TEST_debug) $(AST_TEST_release) | build/ast_tests
	"$(AST_TEST_debug)"
	"$(AST_TEST_release)"

test-lexer: $(LEXER_TEST_debug) $(LEXER_TEST_release) $(HEADER_CHECK_debug) $(HEADER_CHECK_release)
	"$(LEXER_TEST_debug)"
	"$(LEXER_TEST_release)"

test-semantic: $(SEMANTIC_TEST_debug) $(SEMANTIC_TEST_release)
	"$(SEMANTIC_TEST_debug)"
	"$(SEMANTIC_TEST_release)"

test-ttac: $(TTAC_TEST_debug) $(TTAC_TEST_release)
	"$(TTAC_TEST_debug)"
	"$(TTAC_TEST_release)"

test-backend: $(BACKEND_TEST_debug) $(BACKEND_TEST_release)
	"$(BACKEND_TEST_debug)"
	"$(BACKEND_TEST_release)"

ifeq ($(HOST_IS_WINDOWS),1)
test-cli: test-ast $(CLI_debug) $(CLI_release)
	"$(POWERSHELL)" -NoProfile -File tests/check_ast_cli.ps1 -CliPath "$(CLI_debug)" -GraphvizDotPath "$(DOT)"
	"$(POWERSHELL)" -NoProfile -File tests/check_ast_cli.ps1 -CliPath "$(CLI_release)" -GraphvizDotPath "$(DOT)"
	"$(POWERSHELL)" -NoProfile -File tests/check_semantic_cli.ps1 -CliPath "$(CLI_debug)"
	"$(POWERSHELL)" -NoProfile -File tests/check_semantic_cli.ps1 -CliPath "$(CLI_release)"
	"$(POWERSHELL)" -NoProfile -File tests/check_ttac_cli.ps1 -CliPath "$(CLI_debug)"
	"$(POWERSHELL)" -NoProfile -File tests/check_ttac_cli.ps1 -CliPath "$(CLI_release)"
	"$(POWERSHELL)" -NoProfile -File tests/check_backend_cli.ps1 -CliPath "$(CLI_debug)"
	"$(POWERSHELL)" -NoProfile -File tests/check_backend_cli.ps1 -CliPath "$(CLI_release)"
else
test-cli: test-ast $(CLI_debug) $(CLI_release)
	sh tests/check_cli_posix.sh "$(CLI_debug)" "$(DOT)"
	sh tests/check_cli_posix.sh "$(CLI_release)" "$(DOT)"
endif

clean:
	@test -f grammar/minic.y && test -f src/driver/minic_main.c
	rm -rf -- build/generated build/ast/debug build/ast/release build/wsl/debug build/wsl/release build/ast_tests build/lexer_tests
	rm -f -- bin/minic.exe bin/minic bin/.minic-config bin/.minic-wsl-config

help:
	@printf '%s\n' 'make [-j]                 Debug CLI -> bin/minic(.exe)' \
	    'make release             Release CLI -> bin/minic(.exe)' \
	    'make CONFIG=release      Select a build configuration' \
	    'make build-tests         Build tests for CONFIG (do not run)' \
	    'make [-j] test           Debug/Release full compiler, assembler, linker, CLI and Graphviz' \
	    'make test-ast            Debug/Release AST tests' \
	    'make test-lexer          Debug/Release lexer tests and header checks' \
	    'make test-semantic       Debug/Release static semantic tests' \
	    'make test-ttac           Debug/Release TTAC lowering, validation and optimization tests' \
	    'make test-backend        Debug/Release RV32 codegen, assembler, RVC and linker tests' \
	    'make clean               Remove generated build/test artifacts' \
	    'Override: MSYS_ROOT CC BISON FLEX POWERSHELL DOT CPPFLAGS CFLAGS LDFLAGS LDLIBS'

-include $(sort $(ALL_DEPENDENCIES))
