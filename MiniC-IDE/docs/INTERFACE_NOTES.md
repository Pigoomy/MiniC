# 接口核对记录

> 核对日期：2026-12-29  
> 用途：IDE V0.1–V0.5.1 的调用依据。实现只依赖这里已经核对过的接口，不把 README 示例或旧报告当成规范本身。

## 1. 核对基线

| 项目 | 结果 |
| --- | --- |
| 工作区 | `D:\综合课程设计大作业` |
| MiniC 提交 | `92876ea74ec3370187de48942bea056342818934` |
| MiniC 可执行文件 | `MiniC\bin\minic.exe`，Release，由当前提交源码在本机构建 |
| `minic.exe` SHA-256 | `D92D002A1A828532C4BD13D3CC22D2344B63EC22D06BFE3B3722DE9E5384967A` |
| 端口目录 | `MiniC\docs\ports_minisys_rv.txt` |
| 实测环境 | Windows，系统 Python 3.12.4，Tkinter 8.6，MSYS2 位于 `D:\Msys2-x86_64` |

## 2. 命令行入口与退出码

核对文件：`MiniC/src/driver/minic_main.c`，重点为参数循环（约 457–713 行）、`--assemble` 分支（约 715–753 行）、C 编译主流程（约 755–837 行）、`run_compile_pipeline`（约 141–314 行）、`run_assemble_cli`（约 316–379 行）、`run_link_cli`（约 381–455 行）。

确认的 CLI 约定：

- `--emit-coe` 是 C 源程序的一站式输出模式，不是单独的链接器模式。
- `--ports=FILE` 用来把符号端口名加载进端口目录。代码里的 `port_catalog_init_minisys_rv` 实际只初始化空目录，**因此 IDE 必须显式传 `--ports=<目录文件>`**，不能因为端口名“内建”就不传。
- `--opt` 打开全部 TTAC 优化和全部后端优化；如果未另行指定 `--backend-opt`，也包含 RV32C 压缩。IDE 的默认构建命令沿用仓库示例 `--opt`。
- `--emit-coe` 的默认输出名是当前工作目录下的 `prgmip32.coe` 与 `dmem32.coe`（`minic_main.c` 约 488–489 行）。IDE 必须显式提供两个输出参数，推荐传绝对路径并设置独立输出目录，避免写到仓库根目录或覆盖别人的产物。
- 代码允许只指定其中一个输出名，另一个仍按默认名写到当前目录。IDE 始终同时显式传入两个，避免任何隐式落盘位置。
- `--emit-coe` 与 `--prgmip32` / `--dmem32` 名称重复时会返回 2。
- 退出码应按源码分支和实际输出解释：
  - `0`：程序正常结束且输出写入成功；
  - `1`：常见于用户程序错误、解析错误、语义诊断或映像生成失败等输入/处理失败路径；
  - `2`：常见于命令行用法冲突、文件/资源/I/O 问题或其他工具失败路径。
- 结论：**不能把“非 0”一律叫作语法错误，也不能只凭退出码细化原因；必须显示原始 stderr/stdout。** V0.1–V0.3 直接完整展示两类输出。

## 3. 一站式映像生成

核对文件：`MiniC/src/codegen/minisys_image.c`（完整阅读）、`MiniC/include/minisys_image.h`、`MiniC/include/minisys_codegen.h`、`MiniC/src/codegen/minisys_codegen.c` 中系统汇编入口。

- `minisys_emit_image_with_stats` 的流程是：生成含 BIOS、启动入口与中断包装的系统汇编 → 写入临时文件并读回 → 自动调用汇编器 `minisys_assemble_string` → 检查指令容量 → 调用 `linker_link`。
- 因此 IDE 只调用一次 `minic.exe --emit-coe ...`，内部已经覆盖编译器、汇编器和链接器；IDE 不重复做这些步骤。
- 调用形式（IDE 实际使用绝对路径的参数列表）：

```text
MiniC\bin\minic.exe
  --ports=<MiniC\docs\ports_minisys_rv.txt>
  --opt
  --emit-coe
  --prgmip32=<输出目录>\prgmip32.coe
  --dmem32=<输出目录>\dmem32.coe
  <源文件绝对路径.mc>
```

- 成功结果：写出深度 16384 字的 IMEM 和 DMEM 映像。实测一个板级例子每个 COE 为 **163,902 字节**，开头为 `memory_initialization_radix=16;`，随后是 `memory_initialization_vector=` 和 16384 个 32 位十六进制字。
- 实测已知结果：`examples/semantic_demo.mc` 可以成功生成两个 COE（`--opt --emit-coe --ports=...`）。
- 失败细节限制：`--emit-coe` 的内部汇编器/链接器失败时，驱动层可能只向 stderr 打印一条通用失败文字（`minisys_emit_image_with_stats` 失败分支）；不是每次失败都有“文件:行:列”。所以 V0.1–V0.3 的“构建输出”必须保留原始日志，不能假设每一行都可解析成源码位置。

## 4. 错误诊断格式（为后续 V0.4 留依据）

已从源码核对；V0.1–V0.3 只原样显示，V0.4 按本节确认的格式解析为问题列表，同时保留原始日志与解析不了的行。

| 来源 | 核对文件 | 已确认的输出形态 |
| --- | --- | --- |
| 词法 | `MiniC/grammar/minic.l` 约 136–145 行 | `文件:行:列: lexical error: 描述 near '文本'` |
| 语法 | `MiniC/grammar/minic.y` 约 942–950 行 | `文件:行:列: <Bison 消息>`，典型消息含 `syntax error` |
| 语义 | `MiniC/src/semantic/semantic.c` 约 60–70 行 | `文件:行:列: error [SS-xxx]: 消息`，可有多条 |
| 汇编（独立模式） | `MiniC/src/driver/minic_main.c` 约 333–345 行 | `文件:行:1: assembly error: 消息` |
| 链接/元数据 | `minic_main.c` 约 410–446 行 | 可能为 `文件:1:1: link error: ...`，也可能只有通用失败行 |

结论：先保留完整原始输出，V0.4 逐类匹配；解析失败不能吞日志。当前 `diagnostics.py` 的解析规则即按本表实现，并额外兼容 `warning [SS-xxx]`、通用 `file:line:col: message`、ANSI 颜色转义、CRLF、Windows 盘符与路径空格。真实运行复核：`invalid_lexical.mc` 词法错误 4:13 + 后续语法错误 4:13；`invalid_syntax.mc` 语法错误 5:1；`invalid_semantic.mc` 语义 `SS-FUNC-02` 1:1。

## 5. COE 与当前硬件 RTL 的真实衔接

核对文件：

- `Minisys-RV/rtl/soc/rv_imem_ram.sv` 约 28–31 行：`initial` 中调用 `$readmemh(INIT_FILE, mem)`；
- `Minisys-RV/rtl/soc/rv_dmem_ram.sv` 约 37–40 行：同样调用 `$readmemh`；
- `Minisys-RV/rtl/soc/minisys_rv_top.sv` 约 12–13、237、259 行：把 `IMEM_INIT_FILE` / `DMEM_INIT_FILE` 参数传给 RAM；
- `Minisys-RV/scripts/sim_c_app.tcl` 约 11–35 行：调用 `minic --emit-coe` 后，先用 Tcl 过程 `coe_to_hex` 把 COE 的向量部分提取为每行一个 8 位十六进制字的 `.hex`，再交给 VHDL/仿真 testbench；
- `Minisys-RV/tb/tb_minisys_c_app.sv` 约 31–32 行：RTL 仿真实例使用 `showcase_imem.hex` / `showcase_dmem.hex`，而不是直接使用 `.coe`。

**重要修正：** `--emit-coe` 产出的 `.coe` 是带 `memory_initialization_radix` 头的 Vivado 初始化格式，不是 `$readmemh` 可直接读的纯 hex。当前硬件仿真脚本明确做了一次 COE → HEX 转换。因此：

- IDE V0.1–V0.3 的验收终点仍是“得到两份正确的 COE”，和 MiniC 官方命令一致；
- 交付给硬件仿真时，需要沿用现有的 `sim_c_app.tcl` 转换方式，或在以后版本/GUI 外增加“导出纯 HEX”的步骤；
- 不能写“当前 RTL 的 `$readmemh` 可以直接加载这两个 COE”。若要直接在线加载，现有 `Minisys-RV/scripts/uart_download.py` 能读取 COE，这是另一条链路，不是当前仿真脚本的固化路径。

这条修正已写入使用说明和工作日志，后续测试的自动化交接只比较 COE 本身，不伪造“已上板验证”。

## 6. 本机运行约束

- 仓库 Makefile 默认 MSYS2 根为 `C:\msys64`；本机是 `D:\Msys2-x86_64`。这只影响重新构建 C 工具链，不影响 IDE 调用已有 `bin\minic.exe`。
- 原版 CLI 测试脚本依赖 PowerShell 7 的 `pwsh`，本机只有 Windows PowerShell 5.1；IDE 自身使用 Python 标准库 `subprocess` 直接调用 `minic.exe`，不依赖这些 PowerShell 测试脚本。
- 已用真实的 `minic.exe` 实测成功生成 COE；IDE 的自动化构建测试使用真实的 `examples/semantic_demo.mc` 作为输入，不用模拟假数据替代主路径。

## 7. V0.4 新增调用行为与实测

### 7.1 后台进程、取消与成功判定

- `Toolchain.build` 以 `subprocess.Popen` 参数列表启动 `minic.exe`，`stdout`、`stderr` 均为管道，`cwd` 为独立输出目录；仍不经过 shell、不修改编译器。
- `BuildJob`（`build_job.py`）在独立线程调用它；主线程仅用 `root.after` 轮询完成事件。取消事件与子进程句柄登记配合，`build_job.cancel()` 对仍在运行的子进程调用 `kill()`；`communicate()` 返回取消结果并清理产物。
- 成功判定比 V0.1–V0.3 更严格：退出码必须为 0；两份最终输出必须都是非空普通文件，且时间戳不早于本次尝试开始前一秒（给粗粒度时间戳留余量）；开始前旧产物已删除。任一条件不满足时，两份产物都清理。

### 7.2 共享临时目录导致 `tmpfile()` 失败的实测

- 实测环境一度直接调用 `minic.exe --emit-coe` 失败：退出码 1，stderr 只有 `Minisys system image generation failed: invalid RAM layout, unresolved symbol, assembly failure or I/O error`，无论源文件与输出目录为何。
- 分段复核：同参数 `--emit-system-asm` 成功，保存其输出后单独 `--assemble`、`--link` 均成功（退出码 0）；仅 `--emit-coe`/`--emit-bin` 在共享系统 `TEMP` 下失败。
- 控制变量复核：仅把子进程的 `TEMP`、`TMP` 环境变量改为一个新的空目录，同一条 `--emit-coe` 命令立即成功；换回原共享 TEMP 又失败。源码中 `minisys_image.c` 的 `tmpfile()` 位于该一站式流程内。因此判断为共享 TEMP 状态导致编译器内 UCRT `tmpfile()` 失败，不是参数、源文件或输出文件冲突。
- IDE 的应对：`Toolchain.build` 在输出目录内创建唯一的 `.minic-tmp-*` 目录，Popen 时只覆盖该子进程的 `TEMP`/`TMP`；`finally` 中清理。未修改 `MiniC` 二进制或源码。回归测试 `test_build_uses_private_temp_not_an_unusable_shared_temp` 验证把共享 TEMP 指向不存在的目录时，真实构建仍成功。

### 7.3 工具链配置与诊断解析

- 图形设置保存 `minic_exe` 与 `ports_file`，验证两者存在后才应用；命令行仍按第 2–3 节固定格式构造，不做 shell 拼接。
- 诊断解析的级别、类别、规则编号与消息只影响问题列表显示和跳转，不替代编译器判断；原始 stdout/stderr 和退出码仍完整保留在“构建输出”。
- 问题跳转使用编译器给出的 1 起始行列，交给 `Text` 时转换为 0 起始；行或列超过当前文件长度时夹取到有效范围，避免异常。
- 最新实测基线（2026-12-29）：`minic.exe` SHA-256 仍为 `D92D002A1A828532C4BD13D3CC22D2344B63EC22D06BFE3B3722DE9E5384967A`；`semantic_demo.mc` 直出/经 IDE 的两份 COE 哈希仍为 `c3141760…a125` / `b55dcb96…de66`，与 V0.3 基线一致。

## 8. V0.5 涉及的规则与修正

- **构建临时目录再修正**：V0.4 小结中的 `tempfile.mkdtemp` 方案在 Windows 权限环境下会创建受限 ACL 目录，曾令子编译器无法访问、再次触发 `tmpfile()` 失败并留下无法清理的临时目录。V0.5 改为在输出目录内用 `uuid` 随机名执行普通 `Path.mkdir`（继承输出目录 ACL），仍只对子进程覆盖 `TEMP/TMP`，结束后 `finally` 清理；真实构建和回归测试均通过，未修改 `MiniC` 源码或二进制。
- **端口目录完整字段**：`MiniC/docs/ports_minisys_rv.txt` 的列顺序为 `NAME ADDRESS WIDTH ACCESS`（空格/注释说明见目录头）。IDE 的 `load_port_catalog` 读取地址（十六进制）、位宽（整数）与访问权限（r/w/rw），用于悬停信息；访问权限文案映射仅用于显示，不代替编译器 MMIO 静态检查。当前真实目录读到 27 项，`LED_LOW = 0xFFFFFC60 / 16 / rw`。
- **语义着色边界**：`analysis.py` 是纯视觉的保守结构扫描，只识别顶层函数（原型/定义）与顶层全局对象，并排除被局部变量/形参遮蔽的全局引用；它不判断类型、不验证函数实参、不替代 `minic.exe`。所有源码错误仍只来自构建输出/问题列表。
- **折叠区域**：顶层函数由返回类型行到闭花括号、函数体之外的嵌套多行花括号块、跨行块注释。折叠是 Tk `elide` 视觉标签，不改变磁盘文本；问题、查找、大纲跳转会先展开所在区域。
- **编辑器智能行为**：括号匹配/自动闭合/自动缩进与查找替换都是 IDE 本地编辑逻辑，不改变编译器命令行或 COE 产物；真实成功判定、取消与私有临时目录规则继续沿用第 7 节。
- **复核实测**：V0.5 全量 117 项测试通过；`semantic_demo.mc`、`highlight_sample.mc`、`valid_basic.mc` 的 COE 哈希与 V0.3/V0.4 基线一致；`MiniC/` 与 `Minisys-RV/` 工作树保持干净。

## 9. V0.5.1 顶部菜单化（仅 UI 入口调整）

- `popup_menu.py` 的“文件 / 工具”下拉菜单只调用原有 `new_file`、`open_file_dialog`、`save_current`、`save_file_as`、`close` 及原有视图切换/查找/设置方法；没有改变 `minic.exe` 参数、构建成功判定、取消、端口目录或诊断解析。
- 新增 `NewItemDialog(..., initial_mode="folder")` 与 `MainWindow.new_file(initial_mode)` / `ask_new_item(initial_mode)`，仅用于让 `文件 → 新建文件夹…` 对话框以文件夹模式直接打开；对话框仍可切换回文件模式，原 `Ctrl+N` 默认行为不变。
- V0.5.1 全量 119 项测试通过；`semantic_demo` 的真实 COE 哈希仍为 `c3141760…a125` / `b55dcb96…de66`，`MiniC/`、`Minisys-RV/` 工作树保持干净。
- **PR 仓库内集成（2026-12-30）**：`MiniC-IDE/` 提交到 `Pigoomy/MiniC` 仓库根时，默认工具链/端口目录自动改用仓库内布局 `<MiniC>/bin/minic.exe`、`<MiniC>/docs/ports_minisys_rv.txt`；独立同级布局仍走 `../MiniC/bin/minic.exe`、`../MiniC/docs/ports_minisys_rv.txt`。检测逻辑为纯函数 `toolchain._default_toolchain_paths(ide_root)`，仅影响默认值，用户设置仍可覆盖；构建参数、COE、诊断格式与成功判定不变。
