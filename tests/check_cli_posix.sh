#!/bin/sh
# MiniC CLI 与 Graphviz 集成检查（WSL / POSIX 环境）
# 覆盖 AST、静态语义、TTAC + 局部优化、RV32 代码生成、两遍汇编器（含 RVC）与链接器全部断言。
set -eu

CLI_PATH="${1:?missing CLI_PATH}"
DOT_BIN="${2:-}"

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PROJECT_ROOT="$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

if [ ! -x "$CLI_PATH" ]; then
    echo "CLI binary not executable: $CLI_PATH" >&2
    exit 1
fi

if [ -z "$DOT_BIN" ]; then
    if command -v dot >/dev/null 2>&1; then
        DOT_BIN="$(command -v dot)"
    else
        for candidate in \
            "/mnt/c/Program Files/Graphviz/bin/dot.exe" \
            "/mnt/c/Program Files (x86)/Graphviz/bin/dot.exe" \
            "/mnt/d/Program Files/Graphviz/bin/dot.exe" \
            "/mnt/d/Program Files (x86)/Graphviz/bin/dot.exe" \
            "/mnt/e/Program Files/Graphviz/bin/dot.exe" \
            "/mnt/e/Program Files (x86)/Graphviz/bin/dot.exe"
        do
            if [ -x "$candidate" ]; then
                DOT_BIN="$candidate"
                break
            fi
        done
    fi
fi

expect_code() {
    expected="$1"
    shift
    set +e
    out="$("$@" 2>&1)"
    actual=$?
    set -e
    if [ "$actual" -ne "$expected" ]; then
        echo "CLI exit code mismatch: expected $expected, got $actual; cmd: $*" >&2
        echo "$out" >&2
        exit 1
    fi
    printf '%s' "$out"
}

expect_stdin() {
    expected="$1"
    src="$2"
    shift 2
    set +e
    out="$(printf '%s' "$src" | "$CLI_PATH" "$@" - 2>&1)"
    actual=$?
    set -e
    if [ "$actual" -ne "$expected" ]; then
        echo "CLI stdin exit code mismatch: expected $expected, got $actual; src: $src; opts: $*" >&2
        echo "$out" >&2
        exit 1
    fi
    printf '%s' "$out"
}

assert_contains() {
    haystack="$1"
    needle="$2"
    label="$3"
    case "$haystack" in
        *"$needle"*) ;;
        *)
            echo "Assertion failed ($label): missing '$needle'" >&2
            echo "$haystack" >&2
            exit 1
            ;;
    esac
}

# 1. AST 与 Graphviz 检查
ast_out="$(expect_code 0 "$CLI_PATH" --dump-ast examples/ast_demo.mc)"
assert_contains "$ast_out" "root: TranslationUnit" "AST root"

dot_out="$(expect_code 0 "$CLI_PATH" --dump-ast-dot examples/ast_demo.mc)"
assert_contains "$dot_out" "digraph" "DOT header"

if [ -n "$DOT_BIN" ]; then
    mkdir -p build/ast_tests
    printf '%s\n' "$dot_out" | "$DOT_BIN" -Tsvg -o build/ast_tests/cli_demo.svg
    "$DOT_BIN" -Tsvg build/ast_tests/ast_demo.dot -o build/ast_tests/ast_demo.svg
    "$DOT_BIN" -Tsvg build/ast_tests/escaping.dot -o build/ast_tests/escaping.svg
    "$DOT_BIN" -Tpng build/ast_tests/ast_demo.dot -o build/ast_tests/ast_demo.png
fi

expect_stdin 0 'void main(void){}' >/dev/null
expect_stdin 1 'void main(void){' >/dev/null
expect_code 2 "$CLI_PATH" --emit-asm examples/ast_demo.mc >/dev/null
expect_code 2 "$CLI_PATH" --dump-ast --dump-ast-dot examples/ast_demo.mc >/dev/null

# 2. 静态语义 CLI 检查
expect_stdin 0 'int x;' --check-syntax >/dev/null
out="$(expect_stdin 1 'int x;')"
assert_contains "$out" "SS-FUNC-02" "missing main"

out="$(expect_stdin 1 'void main(void){if(0){missing=1;break;}return 1;}')"
assert_contains "$out" "SS-NAME-01" "unreachable name"
assert_contains "$out" "SS-STMT-03" "unreachable break"
assert_contains "$out" "SS-STMT-04" "void return expr"

out="$(expect_stdin 0 'int x;' --dump-ast)"
assert_contains "$out" "TranslationUnit" "AST dump without main"
expect_stdin 1 'int x;' --check-semantics --dump-ast >/dev/null

out="$(expect_stdin 0 'int x;' --dump-symbols)"
assert_contains "$out" "object x" "symbols dump"
expect_stdin 1 'int x;' --check-semantics --dump-symbols >/dev/null

out="$(expect_stdin 0 'void main(void){short s;int x;x=s;s=x;}' --dump-types)"
assert_contains "$out" "sext.i16.i32" "sext"
assert_contains "$out" "trunc.i32.i16" "trunc"
assert_contains "$out" "read.i32" "read"

out="$(expect_stdin 0 'int f(void){while(1){}} void main(void){}' --dump-flow)"
assert_contains "$out" "FunctionDef fallthrough=no" "flow fallthrough"
assert_contains "$out" "implicit-retvoid=yes" "flow implicit-retvoid"

expect_stdin 0 'void main(void){$EXAMPLE_OUTPUT=$EXAMPLE_INPUT;}' --ports=examples/ports_demo.txt >/dev/null
out="$(expect_stdin 1 'void main(void){$EXAMPLE_INPUT=1;}' --ports=examples/ports_demo.txt)"
assert_contains "$out" "SS-MMIO-03" "port write permission"
out="$(expect_stdin 1 'int EXAMPLE_INPUT;void main(void){}' --ports=examples/ports_demo.txt)"
assert_contains "$out" "SS-NAME-04" "port reserved name"
expect_stdin 2 'void main(void){}' --ports=build/nonexistent-semantic-ports.txt >/dev/null
expect_stdin 2 'void main(void){}' --ports= >/dev/null
expect_stdin 2 'void main(void){}' --check-syntax --dump-types >/dev/null
expect_stdin 2 'void main(void){}' --check-syntax --check-semantics >/dev/null
expect_stdin 2 'void main(void){}' --dump-types --dump-flow >/dev/null
expect_code 0 "$CLI_PATH" --check-semantics examples/semantic_demo.mc >/dev/null

# 3. TTAC 与局部优化 CLI 检查
ttac_out="$(expect_stdin 0 'int g; int inc(short x){return x + 1;} void main(void){g = inc(5);}' --dump-ttac)"
assert_contains "$ttac_out" "module minic" "TTAC module"
assert_contains "$ttac_out" "global @g : i32, zero" "TTAC global"
assert_contains "$ttac_out" "define func @inc(%arg.x:i16) -> i32" "TTAC func sig"
assert_contains "$ttac_out" "store.i16 %arg.x:i16, &x:addr<i16>" "TTAC param slot"
assert_contains "$ttac_out" "sext.i16.i32" "TTAC sext"
assert_contains "$ttac_out" "trunc.i32.i16 5:i32" "TTAC trunc"
assert_contains "$ttac_out" "param.1 i16" "TTAC param"
assert_contains "$ttac_out" "call.i32 @inc, argc=1" "TTAC call"

opt_out="$(expect_stdin 0 'void main(void){int x; x = (2 + 3) * 8; $0xfffffc60 = x;}' --dump-ttac --opt --opt-stats)"
assert_contains "$opt_out" "; ttac-opt:" "opt stats"
assert_contains "$opt_out" "volatile_store16 -928:i32, 40:i32" "folded volatile store"
case "$opt_out" in
    *0x*)
        echo "Illegal 0x hex found in TTAC output" >&2
        exit 1
        ;;
esac

port_ttac="$(expect_stdin 0 'void main(void){$LED_LOW = $SW_LOW;}' --ports=docs/ports_minisys_rv.txt --dump-ttac --opt)"
assert_contains "$port_ttac" "volatile_load16 -912:i32" "SW_LOW decimal"
assert_contains "$port_ttac" "volatile_store16 -928:i32" "LED_LOW decimal"

expect_stdin 0 'void main(void){}' --opt=mem-forward,const-fold,copy-prop,cse,dce >/dev/null
expect_stdin 2 'void main(void){}' --opt=unknown-pass >/dev/null
expect_stdin 2 'void main(void){}' --check-syntax --dump-ttac >/dev/null
expect_stdin 2 'void main(void){}' --dump-ast --opt >/dev/null
expect_stdin 1 'int only_global;' --dump-ttac >/dev/null

# 4. RV32 后端、两遍汇编器（含 RVC）与哈佛链接器 CLI 检查
mach_out="$(expect_stdin 0 'int add(int a,int b){return a+b;} void main(void){add(1,2);}' --opt --dump-machine)"
assert_contains "$mach_out" "function @add: frame=0B leaf=yes save_ra=no" "leaf frame elided"

asm_out="$(expect_code 0 "$CLI_PATH" --opt --opt-stats --emit-asm --data-base=0x100 examples/semantic_demo.mc)"
assert_contains "$asm_out" ".globl main" "asm main"
assert_contains "$asm_out" "; ttac-opt:" "ttac opt stats in asm"
assert_contains "$asm_out" "; rv32-codegen:" "backend codegen stats in asm"

TMP_DIR="build/backend_cli_posix_$$"
mkdir -p "$TMP_DIR"
sys_asm="$(expect_code 0 "$CLI_PATH" --opt --emit-system-asm examples/semantic_demo.mc)"
assert_contains "$sys_asm" "_trap_entry:" "trap entry"
printf '%s\n' "$sys_asm" > "$TMP_DIR/sys.s"

expect_code 0 "$CLI_PATH" --assemble --rvc --metadata="$TMP_DIR/sys.meta" --output="$TMP_DIR/sys.bin" "$TMP_DIR/sys.s" >/dev/null
sym_out="$(expect_code 0 "$CLI_PATH" --assemble --rvc --dump-asm-symbols "$TMP_DIR/sys.s")"
assert_contains "$sym_out" "0x00000100 _trap_entry" "trap vector at 0x100"

expect_code 0 "$CLI_PATH" --link --metadata="$TMP_DIR/sys.meta" --prgmip32="$TMP_DIR/prgm.coe" --dmem32="$TMP_DIR/dmem.coe" "$TMP_DIR/sys.bin" >/dev/null
expect_code 0 "$CLI_PATH" --opt --emit-coe --prgmip32="$TMP_DIR/one_p.coe" --dmem32="$TMP_DIR/one_d.coe" examples/semantic_demo.mc >/dev/null
expect_code 0 "$CLI_PATH" --opt --emit-bin --imem-bin="$TMP_DIR/one_i.bin" --dmem-bin="$TMP_DIR/one_d.bin" examples/semantic_demo.mc >/dev/null
rm -rf "$TMP_DIR"

echo "POSIX CLI, Semantics, TTAC, RV32 Backend, Assembler and Linker checks passed: $CLI_PATH"
