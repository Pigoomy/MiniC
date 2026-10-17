# MiniC 编译器

计算机系统课程设计的 MiniC 编译器部分，目标平台为 Minisys-RV / RV32。
当前完成词法、语法、AST 和基础语言必做静态语义分析，尚未实现 TTAC、
中间代码优化或目标代码生成。

## 构建与使用

环境为 Windows、MSYS2 GNU Make 4.3+、Flex、Bison 和 UCRT64 GCC。
CLI/Graphviz 集成检查另需 PowerShell。默认工具目录为 `C:\msys64`，
构建时自动补充进程的工具路径，不要求永久修改系统 PATH。

在项目根目录使用 PowerShell 执行（当前 Make 未加入 PATH 时使用完整路径）：

```powershell
$make = 'C:\msys64\usr\bin\make.exe'
& $make -j4
.\bin\minic.exe --dump-ast examples/ast_demo.mc
.\bin\minic.exe --dump-ast-dot examples/ast_demo.mc
.\bin\minic.exe examples/semantic_demo.mc
.\bin\minic.exe --dump-types examples/semantic_demo.mc
```

在 MSYS2 终端或 Make 已加入 PATH 的环境中，可直接执行 `make -j4`。
生成、编译、链接均由 Makefile 管理；未修改的文件不会重复编译。

无输出选项时检查完整必做静态语义；成功不输出文本。
使用 `--check-syntax` 可单独检查语法；不指定文件或使用 `-` 时读取标准输入。
`--help` 查看用法。所有 `--dump-*` 输出选项相互排斥。
未实现选项（例如 `--emit-asm`）会明确报错，不会静默忽略。

| 选项 | 执行阶段与输出 |
| --- | --- |
| 无选项 / `--check-semantics` | 解析、名称、类型、流、入口与 MMIO 检查 |
| `--check-syntax` | 仅词法/语法检查，不要求存在 `main` |
| `--dump-ast` / `--dump-ast-dot` | 默认仅解析，输出原始文本/DOT AST |
| `--dump-symbols` / `--dump-bindings` | 默认解析并检查名称，输出符号/绑定 |
| `--dump-types` / `--dump-flow` | 完整语义检查后输出类型/转换或流摘要 |
| `--ports=FILE` | 为名称及语义检查载入端口目录；默认目录为空 |

`--check-semantics` 可与 AST、符号或绑定输出组合，要求完整检查成功后再输出。
`--check-syntax` 不能与语义输出组合。纯语法/AST 模式不读取端口目录。
退出码为：`0` 成功，`1` 源程序错误，`2` 命令行、文件读写或资源错误。

常用目标：

```powershell
& $make release                  # 优化版；等价于 CONFIG=release all
& $make debug                    # 调试版；默认 all 使用 CONFIG=debug
& $make -j4 test                 # 两种配置的完整回归，包括 Graphviz
& $make -j4 test-ast             # 只运行两种配置的 AST 测试
& $make -j4 test-lexer           # 只运行两种配置的词法测试与头文件检查
& $make -j4 test-semantic        # 只运行两种配置的静态语义测试
& $make build-tests              # 只构建当前 CONFIG 的测试程序
& $make clean                    # 清理已知生成产物，不删除手写源码
& $make help
```

共用生成文件位于 `build/generated`；对象文件、`.d` 头文件依赖和独立可执行文件
位于 `build/ast/debug` 或 `build/ast/release`。`all`、`debug`、`release` 将所选配置的
CLI 同步到 `bin/minic.exe`；测试使用各自的 CLI，不改变这个兼容入口。
不要在同一次调用中混用 `debug` 和 `release`，因为两者都要更新此入口。

可用 `MSYS_ROOT=D:/msys64` 指定其他 MSYS2 根目录，或覆盖 `CC`、`BISON`、`FLEX`。
额外的预处理、编译和链接参数分别使用 `CPPFLAGS`、`CFLAGS`、`LDFLAGS`、`LDLIBS`；
配置自身的参数为 `debug_CFLAGS`、`release_CFLAGS`。更改命令行工具/编译参数后应先
执行 `clean`，以免复用旧参数生成的对象。这里要求使用 MSYS2 的 Make，
不使用原生 MinGW 的 `mingw32-make` 或 Windows `nmake`。

原 PowerShell 命令仍可使用，但只转发给同一份 Makefile，不再维护编译规则：

```powershell
pwsh -NoProfile -File scripts/build.ps1 -Configuration Release
# 仍支持 -MsysRoot 与 -BuildTests。
```

## Graphviz 预览与测试

```powershell
& $make -j4 test
# 兼容入口：pwsh -NoProfile -File tests/run_ast_tests.ps1
```

完整回归会运行：

- 11 组 AST 测试，分别在调试版和关闭断言的优化版中验证；
- 既有 9 组词法测试的调试版与优化版回归；
- 10 组静态语义测试，包括 130 个接受/拒绝用例、32 个常量运算用例、
  旁表不修改 AST、资源失败、12000 层表达式和 12000 个局部对象；
- CLI 的文本/DOT、符号/绑定、类型/流输出、端口配置、标准输入和退出码检查；
- Graphviz 的 SVG/PNG 渲染，包括文件名转义边界用例。

负例会输出预期的词法/语法诊断。Graphviz 优先从 PATH 定位，随后检查安装登记；
也可通过 Make 变量显式指定，例如：

```powershell
& $make test 'DOT=E:/Program Files (x86)/Graphviz/bin/dot.exe'
```

兼容脚本仍支持 `-GraphvizDotPath '安装目录\bin\dot.exe'`。

生成的预览与可检查产物：

- `build/ast_tests/ast_demo.ast.txt`：文本 AST；
- `build/ast_tests/ast_demo.dot`：DOT 源文件；
- `build/ast_tests/ast_demo.svg`、`ast_demo.png`：Graphviz 渲染结果。

只预览某个程序时，也可直接把 DOT 输出传给 Graphviz：

```powershell
.\bin\minic.exe --dump-ast-dot examples/ast_demo.mc | dot -Tsvg -o build/ast_preview.svg
```

## 结构与边界

| 路径 | 职责 |
| --- | --- |
| `grammar/minic.l`、`minic.y` | 词法与文法，语法动作只构造 AST |
| `include/ast.h`、`src/ast/` | 节点、列表、源文件表、arena、文本/DOT 输出 |
| `include/parser.h`、`src/parser/` | 扫描器与 parser 的生命周期封装 |
| `include/name_resolution.h`、`src/semantic/name_resolution.c` | 双命名空间、作用域、符号与绑定 |
| `include/type_check.h`、`src/semantic/type_check.c` | 声明/字面量、类型、转换、静态常量旁表 |
| `include/flow_check.h`、`src/semantic/flow_check.c` | 结构化流、返回路径、main 与中断入口约束 |
| `include/mmio_check.h`、`src/semantic/mmio_check.c` | 可配置端口目录、地址类型/对齐/权限检查 |
| `src/semantic/semantic.c`、`semantic_print.c` | 无递归树索引、规则诊断与确定输出 |
| `src/driver/minic_main.c` | 当前可运行 CLI |
| `src/driver/minic_full_cli.c` | 从原 `.y` 保留的后续阶段驱动，暂不编译 |
| `tests/lexer/`、`tests/ast/`、`tests/semantic/` | 词法、AST 与静态语义单元/集成测试 |
| `Makefile` | 生成、增量编译、链接、两种配置的测试依赖 |
| `scripts/`、`tests/*.ps1` | 兼容调用入口及 CLI/Graphviz 辅助检查 |

AST 保留括号、字面量原始文本及溢出标记，区分 `$` 读取和写入位置。
文件名、文本、节点和列表由上下文拥有；arena 对象不得逐个 `free`。
parser 成功设置 `context.root`，失败清空根指针；上下文销毁时统一释放。
文本和 DOT 使用确定的先序编号/顺序，不输出内存地址，并通过显式工作栈支持深树。

语法成功不等于程序语义合法。未声明名称、数组长度为零、循环外的 `break`、
缺少 `void main(void)` 等现在由独立的静态语义模块拒绝。AST/文法仍只负责结构，
不执行整数范围裁定、类型转换、短路 lowering、端口目录查询或 RV32 地址/ABI 布局。

## 静态语义与后续降低接口

实现以 `docs/MiniC语言规范_v0.7.md` 第 11 章为基线：

1. 名称解析按源码顺序建立对象/函数两个命名空间。形参和函数顶层局部对象共用作用域；
   函数原型合并时忽略参数名和数组长度，普通递归允许，前向调用仍须原型。
2. Pass A 检查声明、数组长度、字面量范围，并记录逻辑对象大小及全局零初始化。
3. Pass B 计算类型、值类别、静态常量事实，记录标量读取、窄类型符号扩展/截断、
   数组传参和 volatile 低 16 位写入转换；检查赋值、条件、参数与返回形式。
4. Pass C 组合结构化控制流，检查循环跳转、非 void 函数末尾可达性、唯一
   `void main(void)` 与中断函数签名/调用约束；为可正常落出的 void 函数标记隐式返回。
5. 独立 MMIO 检查裁定静态地址对齐，以及命中目录时的 16 位宽度与读写权限。

局部检查不会跳过不可达代码，名称错误也不会使其他节点失去类型和流检查机会。
静态常量使用精确的 32 位位模式运算，为流分析提供事实；这里只做分析，不改写 AST、
不执行常量折叠优化。普通变量读取、调用、前缀自增减和 MMIO 读取不被推断为常量，
但短路不求值的右侧可以未知，且仍须通过局部检查。

公开接口的组合顺序为：

```text
minic_parse_stream
  -> name_resolution_context_init / name_resolution_run
  -> static_analysis_context_init / static_analysis_run
  -> name_binding_find / static_node_info
```

每个分析上下文对应一棵成功解析、无环且保持不变的 AST。名称和类型/流结果各有自己的
arena；不改写 AST 节点，也不依赖 AST 打印模块。`name_binding_find` 返回规范符号或
预定义端口，`static_node_info` 返回类型、值类别、常量、对象大小、转换链表与流摘要。
转换属于父节点的使用位置：例如 `short` 名称的固有类型仍为 `short`，其使用处记录
`sext.i16.i32`，不能把对象自身误改成 `int`。

两次运行同一上下文上的已完成遍次不会重复追加诊断或转换。诊断分别由名称和静态分析
上下文拥有，包含源文件、行列和稳定 `SS-*` 编号，可用对应的 `*_diagnostics_print` 输出。
分析函数返回 false 后应检查 `failed`：true 表示资源失败，否则查看诊断；名称解析存在
普通源错误时仍可运行后续分析以收集更多错误。只有 `static_analysis_run` 成功才允许后续
TTAC 降低；单个节点的 `valid` 不是整棵程序的通过证明。

生命周期销毁顺序为：静态分析上下文、名称上下文、端口目录、AST 上下文。AST、名称结果
和端口配置在被借用期间不能修改或销毁。不同程序应使用独立上下文。

尚未启用可选的局部对象确定赋值分析；未初始化局部读取和动态数组越界不在基础必做规则中
拒绝。保留的 `LanguageProfile` 三个枚举目前都检查完整基础语言，不据此缩减语言或打开
可选分析。对象大小只是逻辑大小，不代表已分配数据区/栈槽，目标布局由后续阶段决定。

## 端口目录与平台边界

Minisys-RV 的 Memory Map 尚未冻结，因此 `port_catalog_init_minisys_rv` **只初始化空目录**，
不沿用旧 MIPS 板的硬编码地址。编译器不依据 I/O 窗口把地址当作接受白名单：未命中目录的
静态偶地址合法；命中后才检查宽度及读写权限。普通 `int` 对象提供的地址始终视为动态，
不根据先前赋值推断目录成员、对齐或权限，也不插入运行时检查。

目录文件每行四列，支持 `#` 注释；名称使用非关键字的 MiniC ASCII 标识符，地址为
十进制或 `0x` 十六进制的 32 位无符号数，权限为 `r`、`w` 或 `rw`。重名/重地址、非法字段
及溢出会报配置错误；载入失败不会破坏原目录。目录名称在对象/函数两个空间中均保留。

```powershell
'void main(void){$EXAMPLE_OUTPUT=$EXAMPLE_INPUT;}' |
    .\bin\minic.exe --ports=examples/ports_demo.txt -
```

`examples/ports_demo.txt` 仅演示配置，不是实际硬件映射。程序源码中的高位地址仍应使用
十六进制位模式；配置文件的地址数值范围不改变 MiniC 十进制字面量规则。

下一阶段是基于 AST 和语义旁表生成平台无关 TTAC，随后才能开展中间代码优化。
语言与 TTAC 规范位于 `docs/`；寄存器、调用约定、指令选择和启动/中断包装仍留给后端。
