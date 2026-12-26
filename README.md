# MiniC 编译器与 RV32IMC 汇编/链接工具链

计算机系统综合课程设计的 MiniC 编译器、两遍 RISC-V 汇编器与哈佛链接器子项目，目标平台为 **Minisys-RV（Artix-7 `xc7a100tfgg484-1` 五级流水 RV32IMC + Zicsr 哈佛架构 SoC）**。

当前已完成 **M0–M4 全部编译器、工具链、BIOS 与综合应用里程碑**：
- **M0（接口规范冻结）**：[MiniC-Minisys-RV课程ABI规范_v1.0.md](docs/MiniC-Minisys-RV课程ABI规范_v1.0.md) 与标准外设端口目录 [ports_minisys_rv.txt](docs/ports_minisys_rv.txt)；
- **前端**：Flex/Bison 词法与语法分析、AST 构造与文本/Graphviz DOT 导出、基础语言必做静态语义分析与可配置 MMIO 检查；
- **M2（中端与机器无关优化）**：AST 到规范化 TTAC v0.27 降级、三模式 `TV-*` 验证器（含 CFG 支配树检查）与五项可独立开关的机器无关局部优化（[MiniC-TTAC降级与机器无关优化设计规范_v1.0.md](docs/MiniC-TTAC降级与机器无关优化设计规范_v1.0.md)）；
- **M3（RV32IMC 后端、架构优化、汇编器与链接器）**：RV32IM 目标代码生成、五项架构相关优化（块内寄存器分配与死局部槽消去、12 位立即数与 `x0` 负偏移外设单指令直访、叶函数栈帧省略、Load-Use 局部指令调度、RV32C 16 位自动压缩）、两遍 RISC-V 汇编器、哈佛链接器以及 `.coe` / UART `.bin` 双模映像生成器（[MiniC-RV32后端优化与汇编链接设计规范_v1.0.md](docs/MiniC-RV32后端优化与汇编链接设计规范_v1.0.md)）；
- **M4（正式 RV32 BIOS 与多模式综合应用）**：带硬件回环 POST 自检、外设安全净化、`.data`/`.bss` 确定性重装、双通道中断分发及同步异常硬件诊断的正式 BIOS（[minisys_bios.s](bios/minisys_bios.s)），以及集成四则计算器、中断数字时钟与音乐闹钟、录制回放电子琴、斐波那契与看门狗恢复的 4 模式综合演示应用（[minisys_showcase_app.mc](examples/minisys_showcase_app.mc)、[MiniC-RV32_BIOS与综合应用设计规范_v1.0.md](docs/MiniC-RV32_BIOS与综合应用设计规范_v1.0.md)）。

## 构建与使用

`Makefile` 同时原生支持 **Windows MSYS2（GNU Make 4.3+ / UCRT64 GCC）** 与 **WSL / Linux（GNU Make 4.3+ / GCC / Flex / Bison）**，两侧对象文件分别隔离在 `build/ast` 与 `build/wsl`：

### 常用全链路命令（WSL / Linux 示例，Windows 下替换为 `.\bin\minic.exe`）

```bash
# 1. 编译构建与全量 Debug/Release 回归测试
make -j4 all test

# 2. 查看规范化 TTAC 或开启五项机器无关优化后的 TTAC
./bin/minic --ports=docs/ports_minisys_rv.txt --dump-ttac examples/semantic_demo.mc
./bin/minic --ports=docs/ports_minisys_rv.txt --dump-ttac --opt --opt-stats examples/semantic_demo.mc

# 3. 生成独立 RV32 汇编或带 _start + 0x0100 M-Mode Trap 包装的完整系统汇编
./bin/minic --ports=docs/ports_minisys_rv.txt --opt --emit-asm --data-base=0x100 source.mc
./bin/minic --ports=docs/ports_minisys_rv.txt --opt --emit-system-asm source.mc > app.s

# 4. 一站式编译为 Vivado BRAM 64KB .coe 映像或板载 UART Loader 在线烧录 .bin 映像
./bin/minic --ports=docs/ports_minisys_rv.txt --opt --emit-coe --prgmip32=build/prgm.coe --dmem32=build/dmem.coe source.mc
./bin/minic --ports=docs/ports_minisys_rv.txt --opt --emit-bin --imem-bin=build/imem.bin --dmem-bin=build/dmem.bin source.mc

# 5. 独立运行两遍 RISC-V 汇编器（含 RV32C 压缩）与哈佛链接器
./bin/minic --assemble --rvc --metadata=build/app.meta --output=build/app.bin app.s
./bin/minic --link --metadata=build/app.meta --prgmip32=build/prgm.coe --dmem32=build/dmem.coe build/app.bin
```

### 命令行选项总表

| 选项 | 说明 |
| --- | --- |
| 无选项 / `--check-semantics` | 解析、名称、类型、控制流、入口与 MMIO 静态语义检查 |
| `--check-syntax` | 仅执行词法/语法检查 |
| `--dump-ast` / `--dump-ast-dot` | 导出原始文本 AST 或 Graphviz DOT |
| `--dump-symbols` / `--dump-bindings` | 导出符号表或名称绑定旁表 |
| `--dump-types` / `--dump-flow` | 导出表达式类型/转换链或结构化控制流摘要 |
| `--dump-ttac` | 导出规范化（或优化后）TTAC v0.27 文本 |
| `--dump-machine` | 导出 RV32 活动记录栈帧规划与结构化机器指令 |
| `--emit-asm --data-base=ADDR` | 输出模块独立 RV32 汇编文本 |
| `--emit-system-asm [--data-base=ADDR]` | 输出含 `_start` 与 `0x0100` Trap 中断包装的完整系统汇编（默认 `data_base=0x100`） |
| `--emit-coe` | 一站式编译汇编链接输出 64KB `prgmip32.coe` 与 `dmem32.coe` |
| `--emit-bin --imem-bin=F [--dmem-bin=F]` | 一站式编译输出可直接通过串口在线烧录的 `imem.bin` / `dmem.bin` |
| `--opt` / `-O1` / `-O0` | 一键开启（或关闭）全部中端 TTAC 优化与后端 RV32IMC 架构优化 |
| `--opt=LIST` | 按需开关中端优化：`all,none,mem-forward,const-fold,copy-prop,cse,dce` |
| `--backend-opt=BLIST` | 按需开关后端优化：`all,none,reg-alloc,imm-fold,leaf-frame,sched,rvc` |
| `--rvc` / `--no-rvc` | 显式启用或禁用 RV32C 16 位压缩指令编码 |
| `--assemble` | 独立运行两遍 RISC-V 汇编器（配合 `--output`、`--hex-dump`、`--dump-asm-symbols`、`--metadata`） |
| `--link` | 独立运行哈佛链接器（配合 `--metadata` 或 `--text-bytes`/`--text-base`/`--data-base` 及可选 `--runtime`） |
| `--ports=FILE` | 加载 MMIO 端口目录（Minisys-RV 硬件目录为 `docs/ports_minisys_rv.txt`） |

## 目录结构

| 路径 | 职责 |
| --- | --- |
| `grammar/` | Flex 词法与 Bison 文法定义 |
| `src/ast/`、`src/parser/` | AST 构造、Arena 内存管理、文本与 DOT 导出 |
| `src/semantic/` | 双命名空间名称解析、类型转换旁表、控制流与 MMIO 检查 |
| `src/ttac/` | TTAC 数据结构、规范打印、三模式 `TV-*` 验证器、AST 降级与五项局部优化 |
| `src/codegen/` | RV32IM 代码生成、架构优化、系统 Trap 包装与一站式映像生成 |
| `src/assembler/` | 两遍 RV32IMC + Zicsr 汇编器（含伪指令展开与不动点分支松弛 RVC 压缩） |
| `src/linker/` | 哈佛链接器、FNV-1a 元数据校验与 `.coe`/`.hex`/`.bin` 写出 |
| `src/driver/minic_main.c` | 统一命令行驱动 |
| `bios/` | 独立 RV32 正式系统 BIOS 固件汇编源码（含 POST 自检与 `0x0100` Trap 分发） |
| `examples/` | 语法/语义/板级基础示例与 4 模式旗舰综合演示应用 `minisys_showcase_app.mc` |
| `tests/` | 词法、AST、静态语义、TTAC、RV32 后端/汇编/链接及 CLI 全套回归测试 |
| `docs/` | 冻结的语言、TTAC、ABI、中后端优化、BIOS 与综合应用设计规范及硬件端口目录 |
