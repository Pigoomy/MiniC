# MiniC IDE

面向本组 **MiniC 语言 / Minisys-RV 工具链**的 Windows 桌面开发前端，当前版本 **v0.5.1**。IDE 本身不实现编译器，只通过既有 CLI 与文件格式连接 `MiniC`、端口目录和 `Minisys-RV` 的仿真/下载脚本。

![MiniC IDE v0.5.1 文件菜单](test-data/screenshots/v0_5_1_file_menu.png)

## 1. 功能概览

- **工作台**：项目树、结构大纲、问题/构建输出面板；顶部 `文件` / `工具` 下拉菜单（新建文件、新建文件夹、打开、保存、另存为；项目、结构、行号、问题、输出、查找、替换、工具链设置）。左侧有项目/结构图标栏，底部有状态栏。
- **编辑**：MiniC 词法高亮 + 函数名/全局变量语义色；括号匹配与自动闭合、自动缩进；当前文件查找替换（`Ctrl+F` / `Ctrl+H`）；代码折叠与结构大纲；端口悬停信息。
- **构建**：在后台线程调用真实 `minic.exe --emit-coe`；可取消、防止重复启动；成功要求退出码 0 且两份 COE 为本次新生成的非空文件；失败清理半成品。
- **诊断**：解析词法、语法、语义 `SS-*`、汇编、链接与警告诊断，支持双击/Enter 跳转；原始 stdout/stderr 始终保留在“构建输出”。
- **文件与设置**：`.mc` 文件读写（UTF-8 无 BOM、LF）、未保存提示、新建文件/文件夹；工具链路径和视图状态保存到用户设置 JSON。
- **界面**：PyCharm 新 UI 风格深色工作台、150% DPI 实测；界面截图见 [`test-data/screenshots/`](test-data/screenshots/)。

**尚未实现**：实时写错即标红、自动补全、多标签页/会话恢复、代码格式化、快速修复、HEX 导出/串口下载、调试器/模拟器、构建历史、主题/字体设置、Git 集成。详见 [`docs/FEATURE_PROPOSALS.md`](docs/FEATURE_PROPOSALS.md)。

## 2. 快速开始

### 环境

- Windows 桌面（已实测 Windows 11 x64、Python **3.12.4**、Tkinter/Tcl-Tk **8.6**）。
- 产品与测试只用 Python 标准库；无需安装 `requirements.txt` 中的任何包（该文件仅声明无第三方依赖）。
- 默认自动识别两种布局：`MiniC-IDE/` 位于 `Pigoomy/MiniC` 仓库根（推荐），或作为独立目录与 `MiniC/` 同级。不依赖 MSYS2 或 Vivado 就能启动 IDE。

在 `Pigoomy/MiniC` 仓库内（本次 PR 的布局）：

```text
<MiniC 仓库>/
├─ bin/minic.exe                # 按 MiniC README 构建后生成，不入库
├─ docs/ports_minisys_rv.txt
├─ examples/
└─ MiniC-IDE/                   # 本目录
```

也支持从原课程工作区直接运行：`<工作区>/MiniC-IDE/` 与 `<工作区>/MiniC/` 同级，`Minisys-RV/` 亦可放在同级。默认路径由 `toolchain._default_toolchain_paths()` 按实际存在的编译器/端口目录判断。

### 启动

```powershell
# 在 MiniC 仓库根执行（先按 MiniC README 构建出 bin/minic.exe）
python -X utf8 MiniC-IDE/run_ide.py
python -X utf8 MiniC-IDE/run_ide.py MiniC-IDE\test-data\inputs\highlight_sample.mc
```

进入 `MiniC-IDE` 后运行 `python -X utf8 run_ide.py [file.mc]`，或双击 `run_ide.bat`（使用 `pythonw.exe`，不保留控制台窗口）。常规流程：`文件 → 新建文件…` 或打开 `.mc` → 编辑 → `F5` 构建 → 在“问题”面板双击定位 → 在“构建输出”用“打开输出目录”查看 COE。

### 配置

- 菜单 `工具 → 工具链设置…`（`Ctrl+Alt+S`）可分别选择 `minic.exe` 与端口目录；保存前校验存在性。
- 用户设置默认路径：`%APPDATA%\MiniC-IDE\settings.json`。字段：`minic_exe`、`ports_file`、`project_visible`、`active_left_panel`（`project`/`outline`）、`line_numbers_visible`、`bottom_visible`、`tool_tab`（`output`/`problems`）。
- 设置缺失或损坏时回退默认值，不阻止启动；设置文件按 UTF-8 JSON 原子写入。

## 3. 与外部组件的接口

IDE 只通过 CLI 参数、文件与进程退出状态和外部组件交互，不修改编译器/硬件源码，不链接任何编译器内部符号。

```text
MiniC-IDE ──(subprocess, stdout/stderr, exit code)──> <MiniC>/bin/minic.exe
     │                                                      │
     │ 读取端口目录（语法/悬停）                              └──> build/<stem>/{prgmip32,dmem32}.coe
     └── ports_minisys_rv.txt                                 │
                                                               ▼（由现有脚本/人工衔接，IDE 不自动调用）
                                       Minisys-RV RTL 仿真 $readmemh 或串口下载工具
```

### 3.1 MiniC 编译器 CLI

- 默认程序与端口目录随布局自动确定：仓库内布局为 `<MiniC>/bin/minic.exe`、`<MiniC>/docs/ports_minisys_rv.txt`；独立同级布局为 `../MiniC/bin/minic.exe`、`../MiniC/docs/ports_minisys_rv.txt`。实际路径可在设置中覆盖。
- 调用形式（参数列表，不经过 shell）：

```text
minic.exe
  --ports=<MiniC>/docs/ports_minisys_rv.txt
  --opt
  --emit-coe
  --prgmip32=<MiniC-IDE>/build/<源文件主名>/prgmip32.coe
  --dmem32=<MiniC-IDE>/build/<源文件主名>/dmem32.coe
  <源文件的绝对路径.mc>
```

- 工作目录为本次专属输出目录；子进程 `TEMP`/`TMP` 指向输出目录内创建的私有临时目录，启动前清理旧 COE，结束后清理临时文件。
- **成功契约**：退出码为 `0`，且 `prgmip32.coe`、`dmem32.coe` 都是本次尝试新生成的非空普通文件；否则视为失败并清理两份产物。退出码 `1` 常为输入/编译/诊断错误，`2` 常为用法/资源/I/O 错误，不把非零退出码一概归类为语法错误。
- `stdout` 与 `stderr` 均捕获并保留在“构建输出”；诊断仅用于定位，不替代编译器判断。已识别的诊断形态包括：
  - 词法：`文件:行:列: lexical error: ...`；
  - 语法：`文件:行:列: syntax error...`（Bison 消息）；
  - 语义：`文件:行:列: error/warning [SS-xxx]: ...`；
  - 汇编/链接：`assembly error`、`link error`；无法解析的行只显示原始日志。
- 取消构建会终止子进程并清理部分产物；构建期间禁用重复构建和工具链设置。
- 验证基线：MiniC 提交 `92876ea74ec3370187de48942bea056342818934`，`minic.exe` SHA-256 `D92D002A1A828532C4BD13D3CC22D2344B63EC22D06BFE3B3722DE9E5384967A`。工具链升级后需重新跑测试并按 [`docs/INTERFACE_NOTES.md`](docs/INTERFACE_NOTES.md) 复核。

### 3.2 端口目录与 MMIO 名称

- 文件：`<MiniC>/docs/ports_minisys_rv.txt`（可配置；独立布局下为 `../MiniC/docs/ports_minisys_rv.txt`），同时传给 `minic.exe --ports=` 并供 IDE 语法高亮/悬停读取。
- 每行格式：`NAME ADDRESS WIDTH ACCESS`，例如 `LED_LOW 0xFFFFFC60 16 rw`；`ACCESS` 可为 `r`、`w`、`rw`，悬停显示为只读/只写/读写。
- 数字地址端口（如 `$0xfffffc60`）可反查目录中的名称；未知端口仍显示地址但不编造位宽或权限。
- 目录共有 27 项（当前基线），IDE 不验证地址是否与硬件冲突，也不替代编译器/硬件的 MMIO 静态检查。

### 3.3 Minisys-RV 仿真、RTL 与下载

- `--emit-coe` 输出的是 **Vivado 初始化格式 `.coe`**（`memory_initialization_radix=16;` + `memory_initialization_vector=...`），不是 `$readmemh` 可直接读取的纯 HEX。当前映像为 16,384 个 32 位字；本基线的每个 COE 为 163,902 字节。
- 当前 `Minisys-RV/rtl/soc/rv_imem_ram.sv` 与 `rv_dmem_ram.sv` 用 `$readmemh`；继续仿真时应沿用既有 `Minisys-RV/scripts/sim_c_app.tcl` 的 `coe_to_hex` 转换（testbench 使用 `showcase_imem.hex` / `showcase_dmem.hex`），或把两份 COE 作为手工输入交给现有链路。
- 现有 `Minisys-RV/scripts/uart_download.py` 能解析 COE 走串口加载，这是另一条已有链路，IDE 当前不会调用它。
- **IDE 不包含**：HEX 自动转换、Vivado/ModelSim/VCS 调用、串口/下载器访问、上板验证、硬件断点/调试。这些边界没有在 IDE 中伪造；A12（HEX/串口）仍在讨论表。

### 3.4 本地文件与数据格式

| 对象 | 位置 / 格式 | 说明 |
| --- | --- | --- |
| MiniC 源文件 | 任意 `.mc`；IDE 保存为 UTF-8（无 BOM）、LF | 外部编辑器可继续打开；读取用 `utf-8-sig` 并统一换行显示 |
| 构建产物 | `build/<源文件主名>/prgmip32.coe`、`dmem32.coe`（默认，可随工作区变化） | `build/` 已 `.gitignore`；启动前清理旧产物，失败/取消不留半成品 |
| 用户设置 | `%APPDATA%\MiniC-IDE\settings.json` | JSON，含工具链路径与视图状态；保存采用临时文件 + `os.replace` |
| 测试夹具 | `test-data/inputs/*.mc`、`ports_test_catalog.txt` | 运行 `run_tests.bat` 所需；测试运行生成的 `test-data/artifacts/` 与 `test-data/tmp/` 已忽略版本控制 |

## 4. 架构与目录

```text
MiniC-IDE/
├─ run_ide.py / run_ide.bat / run_tests.bat / requirements.txt
├─ src/minic_ide/
│  ├─ app.py                   主窗口、菜单、快捷键、构建协调与高亮/折叠桥接
│  ├─ popup_menu.py            顶部深色下拉菜单（勾选、快捷键、禁用、菜单外关闭）
│  ├─ editor.py / editing.py   编辑区封装、括号匹配、自动闭合/缩进、折叠槽
│  ├─ search.py / find_bar.py  当前文件查找替换
│  ├─ highlighter.py / analysis.py  词法+函数/全局语义色、大纲、折叠区域
│  ├─ outline_panel.py / project_panel.py  结构大纲、项目树
│  ├─ new_item_dialog.py       新建文件/文件夹对话框
│  ├─ toolchain.py / build_job.py / diagnostics.py  真实 CLI、后台线程/取消、诊断解析
│  ├─ settings.py / settings_dialog.py  设置读写与工具链配置
│  ├─ icons.py / widgets.py / theme.py  原创图标、控件与深色主题/DPI
│  └─ assets/                  项目树/应用图标 PNG
├─ tests/                      unittest 测试（12 个模块，119 项）
├─ test-data/
│  ├─ inputs/                  测试用 .mc 与端口目录
│  ├─ logs/                    V0.5.1 测试日志
│  ├─ screenshots/             V0.5.1 界面截图
│  ├─ TEST_REPORT.md           当前测试记录
│  └─ SHA256SUMS_v0_5_1.txt    当前留档证据的 SHA-256
├─ docs/
│  ├─ INTERFACE_NOTES.md       CLI、诊断、COE/硬件接口的核对依据
│  ├─ WORK_LOG.md              各版本实现、取舍与调试历史
│  ├─ UI_DESIGN_NOTES.md       PyCharm 参考与界面映射
│  └─ FEATURE_PROPOSALS.md     候选功能、已完成/待讨论状态
└─ .gitignore
```

**数据流**：`app.py` 管理 UI 状态 → `build_job.py` 在后台线程调用 `toolchain.py` → 子进程 `minic.exe` → `diagnostics.py` 解析输出到问题表；`highlighter.py` 向 `analysis.py` 请求结构信息并驱动 `editor.py` 的语义色、折叠和 `outline_panel.py`。IDE 不把语义分析结果用于宣称编译是否成功。

**依赖方向**：界面 → 构建适配层 → 外部 `minic.exe`/端口目录；`toolchain.py` 与 `diagnostics.py` 不依赖 Tk，可单独测试。

## 5. 测试与验证

```powershell
python -X utf8 -m unittest discover -s tests -p "test_*.py" -v
run_tests.bat
```

- **v0.5.1：119 项全部通过**；日志见 [`test-data/logs/unittest_v0_5_1.log`](test-data/logs/unittest_v0_5_1.log)（13.651s）与 [`unittest_via_bat_v0_5_1.log`](test-data/logs/unittest_via_bat_v0_5_1.log)（13.625s）。
- 覆盖真实 `minic.exe` 构建/取消/成功判定/诊断解析/工具链回读，编辑与查找替换，语义/折叠/大纲，端口目录/悬停，新建文件/文件夹，以及顶部“文件 / 工具”菜单的弹出、勾选与命令联动。
- 同一套 119 项测试已在**两种布局**通过：独立同级布局，以及 `MiniC/MiniC-IDE/` 的仓库内布局（14.148s）；后者默认路径解析到 `<MiniC>/bin/minic.exe` 与 `<MiniC>/docs/ports_minisys_rv.txt`。
- 真实参考基线：`semantic_demo.mc` 的两份 COE 哈希分别与 `c3141760…a125`、`b55dcb96…de66` 一致（直出 CLI 与经 IDE 相同）。测试运行的构建产物写到 `test-data/artifacts/v0_5_1/`，该目录按 `.gitignore` 忽略，可由测试重建。
- 截图和日志是当前发布留档；历史版本截图/日志/报告与重复构建产物已在发布清理时从交付目录移出。逐项结果、截图索引与清理记录见 [`test-data/TEST_REPORT.md`](test-data/TEST_REPORT.md)。
- 证据哈希：`SHA256SUMS_v0_5_1.txt` 覆盖当前 9 张截图与 2 份日志。

## 6. 已知边界

- 语义着色仅覆盖**函数名 + 全局变量**（不含局部变量/参数/类型）；折叠与大纲基于保守结构扫描，不替代编译器，不提供实时编译检查。
- 只做 `minic.exe --emit-coe` 一站式构建；不调用孤立汇编/链接模式，不导出纯 HEX，不访问串口、下载器、Vivado 或调试器。
- 当前为单文档界面，无多标签、会话恢复、自动补全、格式化、快速修复、构建历史、主题设置、Git 集成。候选范围和优先级见 [`docs/FEATURE_PROPOSALS.md`](docs/FEATURE_PROPOSALS.md)。
- 仅在 Windows x64、Python 3.12.4 / Tk 8.6 实测；默认工具链/端口路径假定 `MiniC-IDE` 与 `MiniC` 为同级目录，否则请在工具链设置中指定。
- 当前仓库没有指定许可证；公开分发前请按课程/团队要求补充 LICENSE。

## 7. 文档

- [`docs/INTERFACE_NOTES.md`](docs/INTERFACE_NOTES.md)：MiniC CLI、诊断格式、端口目录与 Minisys-RV COE 契约的核对依据，工具链升级时先读此文件。
- [`docs/WORK_LOG.md`](docs/WORK_LOG.md)：V0.1–V0.5.1 的实现、设计取舍与调试过程（历史版本的文件名仅作记录，旧证据已从交付目录归档）。
- [`docs/UI_DESIGN_NOTES.md`](docs/UI_DESIGN_NOTES.md)：PyCharm 新 UI 参考资料、布局映射与截图检查。
- [`docs/FEATURE_PROPOSALS.md`](docs/FEATURE_PROPOSALS.md)：已完成/仍待讨论的功能与验收范围。
- [`test-data/TEST_REPORT.md`](test-data/TEST_REPORT.md)：当前版本全部验证记录、截图哈希与清理说明。
