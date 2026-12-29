# MiniC IDE V0.5.1 测试与回归记录

> 日期：2026-12-29  
> 被测版本：MiniC IDE **v0.5.1**（V0.5 功能回归 + 顶部“文件 / 工具”下拉菜单）  
> 被测工具链：`MiniC\bin\minic.exe`，提交 `92876ea74ec3370187de48942bea056342818934`  
> `minic.exe` SHA-256：`D92D002A1A828532C4BD13D3CC22D2344B63EC22D06BFE3B3722DE9E5384967A`  
> 环境：Windows x64 桌面会话，2560×1600 屏幕、150% 缩放（96 DPI 逻辑），系统 Python 3.12.4，Tk 8.6；产品无第三方 Python 依赖。

本次只改界面入口形态和“新建文件夹…”的对话框初始模式，没有改编译器调用、构建流程、取消、诊断、编辑器行为与语义分析。V0.5 的功能与调试历史保留在 `docs/WORK_LOG.md` 与 `docs/INTERFACE_NOTES.md`；本报告详述 V0.5.1 改动与 119 项全量回归。

## 1. 自动化测试

```powershell
python -X utf8 -m unittest discover -s tests -p "test_*.py" -v
run_tests.bat
```

| 项目 | 结果 |
| --- | --- |
| 总数 | **119 项，全部通过** |
| 直接 unittest | `logs/unittest_v0_5_1.log`：**Ran 119 tests in 13.651s — OK**，退出码 0 |
| `run_tests.bat` | `logs/unittest_via_bat_v0_5_1.log`：**Ran 119 tests in 13.625s — OK**，退出码 0 |

| 测试模块 | 数量 | 相对 V0.5 的变化 |
| --- | ---: | --- |
| `test_app.py` | 25 | +1：顶部菜单分组、勾选状态、实际弹出/关闭/激活；“新建文件夹…”初始模式传参 |
| `test_new_item_dialog.py` | 7 | +1：`initial_mode="folder"` 默认名、提示、模式按钮状态 |
| `test_find_bar.py` | 9 | 不变（含 V0.5 的选区播种、单步撤销、折叠内命中展开） |
| `test_editor.py` | 19 | 不变 |
| `test_highlighter.py` | 10 | 不变 |
| `test_toolchain.py` | 10 | 不变 |
| `test_analysis.py` | 8 | 不变 |
| `test_build_job.py` | 7 | 不变 |
| `test_diagnostics.py` | 7 | 不变 |
| `test_search.py` | 6 | 不变 |
| `test_settings.py` | 6 | 不变 |
| `test_editing.py` | 5 | 不变 |
| **合计** | **119** | **+2** |

V0.5 原有测试中断言旧顶部按钮对象（`new_button`、`project_button`、`outline_button`、`gutter_button`、`problems_button`、`output_button`、`settings_button` 等）的地方已全部改为检查新菜单项状态或项目/结构侧栏按钮；没有通过保留隐藏按钮来让旧测试“凑过去”。测试运行把生成的产物写到 `test-data/artifacts/v0_5_1/unittest/`；该目录按 `.gitignore` 忽略，发布清理时已删除，可由测试重建。

## 2. V0.5.1 顶部菜单化验证

### 2.1 结构

| 预期 | 断言/事实 |
| --- | --- |
| 顶部只保留 `文件`、`工具` 两个菜单入口 + 右端 `取消` / `构建` | 存在 `file_menu_button` / `tools_menu_button`；10 个旧独立按钮属性全部不存在 |
| “文件”选项列 | 依次为 `新建文件…`（Ctrl+N）、`新建文件夹…`、分隔线、`打开…`（Ctrl+O）、分隔线、`保存`（Ctrl+S）、`另存为…`（Ctrl+Shift+S）、分隔线、`退出` |
| “工具”选项列 | `项目`（Alt+1，✓）、`结构`（Alt+7）、`行号`（✓）、`问题`（Alt+6）、`输出`（Alt+4，✓）、分隔线、`查找…`（Ctrl+F）、`替换…`（Ctrl+H）、分隔线、`工具链设置…`（Ctrl+Alt+S） |
| 勾选状态准确 | 加载默认工作区后 `项目`/`行号`/`输出` 为 ✓，`结构`/`问题` 无 ✓；切换行号、项目/结构、问题/输出后 `checked()` 随之变化 |
| 菜单命令接回原功能 | `_tool_menu_items` 的 `command` 直接是原有 `toggle_project_panel` / `toggle_outline_panel` / `toggle_line_numbers` / `toggle_problems_panel` / `toggle_output_panel` / `open_find` / `open_replace` / `open_settings_dialog`；`_file_menu_items` 接回原有新建/打开/保存/另存为/退出 |
| 新建不再丢两种入口 | “文件 → 新建文件…”调用 `new_file("file")`；“新建文件夹…”调用 `new_file("folder")`；两者都进入原 `NewItemDialog`，顶部模式按钮仍可切换；`Ctrl+N` 仍走默认文件模式 |
| 构建期间设置不可用 | `工具链设置…` 的 `enabled()` 在构建中为 False（旧 `settings_button` 断言已换为菜单项断言） |

### 2.2 真实弹出与选择

- 测试里 `.file_menu_button.invoke()` 真正创建 `PopupMenu`（Toplevel）后：`_popup_menu` 非空、`_closed=False`、`file_menu_button.selected=True`、`tools_menu_button.selected=False`，弹出菜单的条目文本等于 `_file_menu_items()` 的结果；`close()` 后 `_popup_menu=None` 且按钮取消蓝底。
- 测试里 `.tools_menu_button.invoke()` 后取 `行号` 项 `_activate(item)`：菜单立即关闭、按钮恢复、行号隐藏、新取的 `行号` 项不再勾选。
- 可见窗口手工探测已验证：向菜单窗口发送真实 `<Escape>` 事件 → 关闭并取消按钮蓝底；在真实菜单 `行号` 文字标签上 `event_generate("<ButtonPress-1>")` → 行号隐藏、菜单关闭；向菜单窗口送一个位于菜单矩形外的坐标点击 → 关闭菜单。另由代码绑定检查：菜单外点击/失去焦点/Escape/关闭主窗口都会释放 grab 与 Toplevel。
- `test_initial_mode_can_open_directly_as_folder`：`NewItemDialog(..., initial_mode="folder")` 的 `mode=="folder"`、文件夹按钮选中、默认名 `new_folder`、提示包含“新文件夹”。应用层测试确认 `new_file("folder")` 传给 `ask_new_item` 的参数为 `"folder"`。

### 2.3 UI 实际抓图与观感

- 可见窗口 2220×1380 客户区（150% 缩放）加载 `highlight_sample.mc` 后：
  - `文件` 菜单实际几何 **405×371px**，锚在文件按钮下方 3px（相对根窗口偏移 278,66）；包含顶部勾选列留白、左标签、右快捷键、三条分隔线。
  - `工具` 菜单实际几何 **427×468px**（偏移 372,66）；`项目/行号/输出` 的 ✓ 和 `工具链设置…` 均可见。
  - 菜单按钮打开时蓝底选中，关闭后恢复；菜单为无系统标题栏的深色浮层，1px 边框，Win32 圆角区域（合成截图四角像素为透明/黑色裁切）；悬停行是更亮的 `hover_strong`。
- 截图产物：
  - `screenshots/v0_5_1_file_menu.png`（根窗口 + 文件菜单）、`v0_5_1_tools_menu.png`（根窗口 + 工具菜单）；
  - `v0_5_1_main.png`、`v0_5_1_outline_fold.png`、`v0_5_1_find_replace.png`、`v0_5_1_new_item.png`、`v0_5_1_port_hover.png`、`v0_5_1_build_error.png`、`v0_5_1_build_success.png`。
- 说明：菜单是独立 Toplevel，`ImageGrab.grab(window=root_hwnd)` 不包含它；两张菜单截图是把**真实根窗口抓图 + 真实菜单窗口抓图按两者实际屏幕相对位置**叠加（未重绘、未改文字），用于避免其他前景窗口和系统输入法条污染。其余为真实窗口抓图。逐张查看确认：顶部不再有拥挤的 14 个按钮，菜单行对齐、快捷键右对齐、文字与 ✓ 可读、无裁切。
- 顺带修正：`_set_build_controls(False)` 以前把按钮文字重置成旧版的“■  取消”，在图标化取消按钮上会重复方块；V0.5.1 改为只保留 stop 图标 + “取消”。

### 2.4 新菜单入口调用的功能继续生效

V0.5 的完整测试用例集合包含在本版 119 项全量测试中并再次通过；其设计与调试过程见 `docs/WORK_LOG.md`。关键不变式包括：

- 真实 `minic.exe` 成功构建并与直接 CLI 参考比对；两份 COE 各 **163,902 字节**；
- 取消后重新构建、防重复构建、严格新产物判定、工具链设置/回读、端口目录刷新；
- 真实词法/语法/语义失败无 COE、问题面板与行列跳转；
- 括号匹配/自动闭合/缩进、查找替换（含单步撤销）、端口悬停、折叠/大纲/语义刷新、新建文件/文件夹未保存保护。

### 2.5 真实工具链结果（V0.5.1，未变）

直接 CLI 参考在某次干净临时目录中运行（输出与测试运行产物已按发布清理删除），退出码 0，stdout/stderr 空：

```text
prgmip32.coe  c31417600f4b02e7de5960f00105ed04a32146daf878d079ade3ee110aeba125  (163,902 字节)
dmem32.coe    b55dcb96e6f5f239c7c19f725803345d64c0cc1b7b21915d8e7f0b171f2dde66  (163,902 字节)
```

V0.5.1 测试和截图流程中实际生成的 COE（`unittest` 的 semantic_demo / valid_basic / highlight_sample / isolated_temp、UI 构建/自动保存/取消场景与截图构建）均与参考/基线一致；生成时 `test-data/artifacts/v0_5_1/` 内没有 `.minic-tmp-*` 残留。该目录属于测试运行产物，已忽略并不随仓库分发。

### 2.6 跨布局验证（PR 到 Pigoomy/MiniC）

- 本次提交目标是 `Pigoomy/MiniC` 仓库根下的 `MiniC-IDE/` 目录；PR 的 diff 只包含该目录，不修改 `MiniC` 原有源码/文档。
- `toolchain._default_toolchain_paths()` 自动识别两种布局：独立同级（`../MiniC/bin/minic.exe`、`../MiniC/docs/ports_minisys_rv.txt`）与同仓库（`<repo>/bin/minic.exe`、`<repo>/docs/ports_minisys_rv.txt`）。`test_default_paths_exist` 在本地同级布局还构造两类夹具，覆盖检测纯函数。
- 从 fork 克隆出 `MiniC/MiniC-IDE/` 布局，复制本机构建好的 `bin/minic.exe` 后进行完整回归：**Ran 119 tests in 14.148s — OK**。此时默认路径完全解析到同仓库 `MiniC/bin/minic.exe` 与 `MiniC/docs/ports_minisys_rv.txt`，并且 `git status` 除待提交的 `MiniC-IDE/` 外没有其他变更；测试生成的 artifacts/tmp/bin 被 `.gitignore` 正确忽略。
- `tests/test_toolchain.py` 不再硬编码“综合课程设计大作业”工作区名：`MINIC_ROOT` 按布局选择，示例路径、默认路径断言和空格参数测试均可在任意目录克隆后通过。

## 3. 画面与证据清单

| 证据 | 说明 |
| --- | --- |
| `screenshots/v0_5_1_main.png` | 新顶部：品牌 + 文件 / 工具 + 取消 / 构建；其余语义色、折叠槽、侧栏、底部面板与 V0.5 一致 |
| `screenshots/v0_5_1_file_menu.png` | 文件下拉菜单展开的真实窗口合成；新建文件/新建文件夹/打开/保存/另存为/退出与快捷键 |
| `screenshots/v0_5_1_tools_menu.png` | 工具下拉菜单展开；项目/结构/行号/问题/输出勾选状态、查找/替换/工具链设置 |
| `screenshots/v0_5_1_outline_fold.png` | 结构大纲 + 折叠函数，顶部菜单化后版本 |
| `screenshots/v0_5_1_find_replace.png` | 查找替换栏，顶部菜单化后版本 |
| `screenshots/v0_5_1_new_item.png` | 新建文件/文件夹对话框（页面未改动，截图哈希同 V0.5 版本，文件名更新） |
| `screenshots/v0_5_1_port_hover.png` | 端口 LED_LOW 悬浮卡片窗口抓图（同 V0.5 版本） |
| `screenshots/v0_5_1_build_error.png` / `v0_5_1_build_success.png` | 真实失败/成功构建在新顶部外观下的截图 |
| `logs/unittest_v0_5_1.log` / `logs/unittest_via_bat_v0_5_1.log` | 119 项全量日志（直接运行 / 批处理） |
| `SHA256SUMS_v0_5_1.txt` | 本版保留的 9 张截图与 2 份日志的 SHA-256 清单 |
| `docs/WORK_LOG.md` | V0.1–V0.5.1 的实现/调试历史；旧报告、旧截图/日志与构建产物在发布清理时已移出交付目录 |

关键截图哈希（SHA-256）：

```text
v0_5_1_main.png          ead070c1034b54afe0ef687f65a6318a291effb4c6f81212893342bfd8a7674c
v0_5_1_file_menu.png     bed9ce7294bf3d595989b2747373b1f659aa60503a2fe85356a827b308b53eca
v0_5_1_tools_menu.png    b1488a687db669dfb37f527d1bffceddbf37cdd5d2a3c7172b58fb332ce702b5
v0_5_1_outline_fold.png  9af67f9b6499081ef806343e3578bf7460b87ad30b9b2364b44843bc037f96e3
v0_5_1_find_replace.png  b80e186fa83c8aee612dc5c875015038f774af8a532be8120b468de72d07831b
v0_5_1_new_item.png      e36a845571dad9cbc376f4ec2183e93f059af8bd392d5e4db1bc6026d2af769a
v0_5_1_port_hover.png    04039949419fc321fc4422c3262dbd1ecd799f22d82007ca00ca9c899bd8d7a4
v0_5_1_build_error.png   8d7306e9fa0c2f9f7be268b328cf97040186a2783718f160c548031921c72302
v0_5_1_build_success.png 30eca077d72cbc4b15d9a3473ae32fceebf1348b5362a6b37bf6516179c078c5
```

最终以 `SHA256SUMS_v0_5_1.txt` 逐条校验为准。

## 4. 已知边界

- 本次没有新增业务功能；所有 V0.5 边界仍成立：语义分析/折叠/大纲是保守视觉辅助，不是编译器；未实现实时诊断/A1、自动补全/A3、多标签/A6、格式化/A10、快速修复/A11、HEX/串口/A12、调试器/A13、构建历史/A14、主题设置/A15、Git/A16。
- 菜单为自定义 Tk 浮层，没有系统菜单的键盘首字母助记符与完整方向键遍历；鼠标点击、Escape、外部点击关闭与快捷键（Ctrl+N/Ctrl+S 等仍是根窗口绑定，在菜单关闭时有效）均可用。菜单文本保持中文。
- 文件菜单的“退出”仍是原 `MainWindow.close()`：有未保存修改时弹确认；取消则主窗口和菜单都不关闭。
- `新建文件夹…` 仍打开带模式切换按钮的新建对话框（默认切到文件夹模式），不是绕过对话框的静默创建；用户可继续切换“新建文件”。
- Win32 圆角使用 `SetWindowRgn`（best-effort），非 Windows 或 API 不可用时回退方角，不影响文字与点击。

## 5. 发布清理记录（2026-12-30）

- 从交付目录移除并搬到工作区同级 `_archive_pre_github_MiniC-IDE/`（不在上传目录中、可恢复）：`test-data/artifacts/` 全部生成产物、`test-data/tmp/`、V0.3–V0.5 旧截图/旧日志/旧报告/旧清单、源码与测试的 `__pycache__`、工作区根级输入法 `debug.log`。
- 交付目录保留：源码、测试、文档、`test-data/inputs/`、V0.5.1 的 9 张截图与 2 份测试日志、当前 `TEST_REPORT.md` 和重写后的 `SHA256SUMS_v0_5_1.txt`。
- `.gitignore` 新增 `/test-data/artifacts/`；测试重新运行可再次生成该目录，不影响当前验证记录。
- 清理是文件整理，不改代码与运行行为；清理后再次运行 119 项测试并重新核对构建产物成功（随后删除重新生成的 artifacts/tmp）。
