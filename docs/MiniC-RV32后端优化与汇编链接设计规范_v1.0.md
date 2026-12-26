# MiniC RV32IMC 后端、架构相关优化与汇编/链接设计规范（v1.0）

- **状态**：已冻结并完成实现验证（M3 里程碑）
- **配套规范**：
  - `docs/MiniC-Minisys-RV课程ABI规范_v1.0.md`
  - `docs/MiniC-TTAC降级与机器无关优化设计规范_v1.0.md`
  - `docs/ports_minisys_rv.txt`

---

## 1. 模块组成与流水线位置

M3 后端工具链位于已验证的 TTAC 中端与 Minisys-RV（Artix-7 `xc7a100tfgg484-1`）哈佛架构硬件之间，包含四个子模块：

1. **RV32 目标代码生成与架构优化器**（`include/minisys_codegen.h`、`src/codegen/minisys_codegen.c`）
2. **两遍 RISC-V 汇编器与 RV32C 压缩编码器**（`include/assembler.h`、`src/assembler/assembler.c`）
3. **哈佛架构链接器与元数据校验器**（`include/linker.h`、`src/linker/linker.c`）
4. **一站式双模系统映像生成器**（`include/minisys_image.h`、`src/codegen/minisys_image.c`）

---

## 2. 物理寄存器划分与固定栈帧契约

后端严格实现《MiniC-Minisys-RV 课程 ABI 规范 v1.0》：

| 物理寄存器 | 后端分配角色 |
| --- | --- |
| `zero` (`x0`) | 常量 `0` 及低区 DMEM（`0..2047`）/ 高区外设窗口（`-1024..-1`）单指令直访基址 |
| `ra` (`x1`) | 函数返回地址（非叶函数或 `-O0` 基线保存在固定帧顶；叶函数在 `leaf-frame` 下免存） |
| `sp` (`x2`) | 栈顶指针，向低地址增长（默认 `INITIAL_SP = 0x0001_0000`；启用 RVC 时非零帧按 16B 对齐） |
| `a0..a7` (`x10..x17`) | 前 8 个传入/传出参数及 `a0` 返回值；叶函数入参原地驻留 `a0..a7`，第 9+ 参数走栈上传参区 |
| `t0..t3` (`x5..x7, x28`) | 基本块内不跨越 `call` 的临时值分配池（caller-saved，免序言保存开销） |
| `s0..s11` (`x8..x9, x18..x27`) | 跨越 `call` 活跃的临时值与非叶函数入参分配池（按实际使用位掩码在序言/尾声保存恢复） |
| `t4, t5` (`x29, x30`) | 专用于溢出栈槽与非常规常量装载暂存，与寄存器分配池完全物理隔离，杜绝寄存器覆写冲突 |
| `t6` (`x31`) | 专用于 `>2047B` 大栈帧偏移、32 位全局符号地址与远跳转暂存 |

跨函数调用与返回边界对窄整数 `i8`（`char`）和 `i16`（`short`）统一采用 **32 位有符号扩展规范载体**。

---

## 3. 五项针对 Minisys-RV 架构的目标相关优化

所有后端优化均可通过 `--backend-opt=reg-alloc,imm-fold,leaf-frame,sched,rvc` 独立开关（`--opt` / `-O1` 默认全开，`-O0` 默认关闭并退回全固定栈槽教学基线）：

1. **基本块末次使用寄存器分配与死局部槽消去（`reg-alloc`）**：
   - 在每个基本块内计算虚拟临时值的精确 `[def_inst, last_use_inst]` 活跃区间及跨 `call` 属性，优先分配 `t0..t3`（不跨调用）与 `s0..s11`（跨调用），末次使用后立即释放物理寄存器复用；
   - 配合 M2 的存储前向传播，若某局部标量对象在全函数内已无任何读取引用（且不存在可能命中栈区的动态 `volatile_load16`），直接消去其栈槽分配与死 `store` 指令。
2. **12 位立即数与 `x0` 负偏移外设单指令直访折叠（`imm-fold`）**：
   - Minisys-RV 整个外设窗口 `0xFFFF_FC00 .. 0xFFFF_FFFF` 的有符号补码恰好为 `-1024 .. -1`，完全落在 RV32 I/S 型指令的 12 位有符号偏移 `[-2048, +2047]` 内。后端将静态地址 `volatile_load16` / `volatile_store16` 直接折叠为单条 `lhu rd, -offset(zero)` / `sh rs, -offset(zero)`，省去地址物化指令；
   - 同理将低区全局标量（`0x0100 .. 0x07FF`）折叠为 `offset(zero)` 单指令访存，将算术/位运算/移位/比较常量折叠为 `addi/andi/ori/xori/slli/srai/srli/slti`，并将紧邻的单次使用 `icmp + br` 融合为单条硬件条件分支指令（`beq/bne/blt/bge`）。
3. **叶函数栈帧省略（`leaf-frame`）**：
   - 静态证明不含 `call` 的叶函数省略 `ra` 保存与恢复；当 `frame_bytes == 0` 时完全省略序言与尾声中的 `sp` 调整（例如 `int add(int a, int b){return a+b;}` 仅生成 `add a0, a0, a1` + `ret` 两条指令）。
4. **面向 5 级流水线的 Load-Use 局部指令调度（`sched`）**：
   - 针对 `rv_core` 五级流水线中 `lb/lh/lw/lbu/lhu` 后紧邻读取目的寄存器产生的 1 周期硬件气泡，在基本块内保持 RAW/WAR/WAW、调用、分支与内存别名安全的前提下，自动将后续独立算术指令提前填充至 Load-Use 延迟槽。
5. **硬件 RV32M 直映射与 RV32C 16 位压缩编码（`rvc`）**：
   - 算术乘、除、取余直接映射为硬件 `rv_muldiv` 模块支持的 `mul`、`div`、`rem` 指令；
   - 汇编器开启 `rvc`（`--rvc` 或 `.option rvc`）时，自动将符合条件的 32 位指令压缩为 16 位 RV32C 指令（`c.addi16sp`、`c.lwsp`、`c.swsp`、`c.lw`、`c.sw`、`c.li`、`c.lui`、`c.addi`、`c.mv`、`c.add`、`c.sub/xor/or/and`、`c.slli/srli/srai/andi`、`c.j`、`c.jal`、`c.jr`、`c.jalr`、`c.beqz`、`c.bnez`、`c.nop`），实测代码密度提升约 25%–35%。

---

## 4. 两遍汇编器、系统中断包装与双模映像生成

### 4.1 单调不动点分支松弛两遍汇编器

汇编器内部采用三阶段流水线：
1. **词法切分与伪指令展开**：支持 `.text`、`.data`、`.org`、`.align`/`.balign`、`.globl`、`.word`/`.half`/`.byte`、`.space`/`.zero`、`.asciz`/`.string`、`.option rvc/norvc`，以及 `li`、`la`、`mv`、`not`、`neg`、`seqz`/`snez`、`beqz`/`bnez`/`bgt`/`ble`、`j`/`jr`/`ret`/`call`、`csrr`/`csrw` 等完整伪指令与 `%hi(...)`/`%lo(...)` 重定位；
2. **单调不动点松弛定址**：当启用 RV32C 时，首轮对满足寄存器约束的分支/跳转乐观按 2 字节排布；若迭代定址后跨度超出 `c.beqz`（`±256B`）或 `c.j/c.jal`（`±2KB`），单调锁定为 4 字节指令；若条件分支跨度超出 `±4KB`（或跳转超出 `±1MB`），自动松弛为 8 字节远跳转序列，确保任意规模程序收敛且无振荡；
3. **小端字节流与元数据输出**：输出 `.text + .data` 紧凑二进制、十六进制转储、符号表及带 FNV-1a 32 位校验和的 `.meta` 链接元数据。

### 4.2 系统启动与 `0x0000_0100` M-Mode Trap 分发包装

在 `--emit-system-asm`、`--emit-coe` 与 `--emit-bin` 模式下，后端自动生成与 `minisys_rv_top.sv` 硬件复位参数（`RESET_PC = 0x0000_0000`、`RESET_MTVEC = 0x0000_0100`）匹配的启动及中断入口：
- `0x0000_0000`（`_start`）：初始化 `sp = 0x0001_0000`、`mtvec = 0x0000_0100`，随后 `call main`，返回后进入 `_halt` 安全停机环；
- `0x0000_0100`（`_trap_entry`）：在栈上分配 64 字节对齐保护帧，保存全部 16 个 caller-saved 寄存器（`ra, t0..t6, a0..a7`），读取 `mcause`：
  - `mcause == 0x8000_0007`（通道 0 / 定时器中断）：自动回调 `interruptServer0()`；
  - `mcause == 0x8000_000B`（通道 1 / PIC 外部中断）：自动回调 `interruptServer1()`；
  - 恢复全部 16 个 caller-saved 寄存器与 `sp`，执行 `mret` 精确返回被中断指令流。

### 4.3 双模硬件加载映像

- **模式 A（Vivado BRAM 固化）**：`--emit-coe` 或 `--link` 直接输出深度为 `16384 × 32-bit`（64 KiB）的 `prgmip32.coe`（未用字填充 `0x00000013` `NOP`）与 `dmem32.coe`；
- **模式 B（UART 在线热加载）**：`--emit-bin` 直接输出裁剪尾部的紧凑小端 `imem.bin` 与 `dmem.bin`，可无缝交由 `minisys-rv/scripts/uart_download.py` 通过板载 `COM6`（115200 8N1）秒级烧入开发板运行。
