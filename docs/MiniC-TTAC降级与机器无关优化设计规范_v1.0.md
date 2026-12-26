# MiniC TTAC 降级与机器无关局部优化设计规范（v1.0）

- **状态**：已冻结并完成实现验证（M2 里程碑）
- **配套规范**：
  - `docs/MiniC语言规范_v0.7.md`
  - `docs/MiniC带类型三地址中间代码规范_v0.27.md`
  - `docs/MiniC-Minisys-RV课程ABI规范_v1.0.md`
  - `docs/ports_minisys_rv.txt`

---

## 1. 模块定位与职责边界

本模块位于 MiniC 前端静态语义分析与 Minisys-RV（RV32IMC）后端代码生成之间，由四部分组成：

1. **TTAC 核心结构与规范化打印器**（`include/ttac.h`、`src/ttac/ttac.c`）
2. **TTAC 静态语义与 `TV-*` 合法性验证器**（`include/ttac_validate.h`、`src/ttac/ttac_validate.c`）
3. **AST 到规范化 TTAC 降级器**（`include/ttac_lower.h`、`src/ttac/ttac_lower.c`）
4. **五项可独立开关的机器无关局部优化器**（`include/ttac_opt.h`、`src/ttac/ttac_opt.c`）

编译流水线契约为：

```text
Flex/Bison 解析 (AstContext)
  -> 名字解析 (NameResolutionContext)
  -> 静态语义与 MMIO 检查 (StaticAnalysisContext)
  -> AST -> 规范化 TTAC 降级 (ttac_lower_translation_unit)
  -> 规范化模式验证 (TTAC_VALIDATE_MINIC_CANONICAL)
  -> [可选] 机器无关局部优化 (ttac_optimize_module)
  -> 优化后模式验证 (TTAC_VALIDATE_MINIC_OPTIMIZED)
  -> TTAC 规范文本输出 (--dump-ttac) 或进入 RV32 后端 (M3)
```

降级与优化过程对前端 `AstContext`、`NameResolutionContext` 和 `StaticAnalysisContext` 保持**严格只读**，所有 IR 节点均在 `TtacContext` 自身的 Arena 中分配并在 `ttac_context_destroy` 时一次性释放。

---

## 2. 核心 IR 表示与规范化打印约定

### 2.1 值类型化的 `TtacType` 与精确位宽常量

- `TtacType` 采用紧凑纯值结构表示 `void`、`i1`、`i8`、`i16`、`i32`、`array[N] of T` 与 `addr<T>`（其中 `T` 为标量整数或一维数组对象类型），无悬空堆指针。
- 常量操作数 `TtacOperand` 以 `int64_t` 保存未截断原始值，确保验证器能够按 **TV-TYPE-04** 准确拦截超界输入（如 `300:i8`、`2:i1`），而不发生宿主静默截断。
- 规范化打印器严格遵循 TTAC v0.27 第 18.3 节：所有合法 `i8/i16/i32` 常量按相应位宽的二进制补码输出**唯一带符号最短十进制形式**，不出现十六进制 `0x` 前缀。例如：
  - `0x80000000` 打印为 `-2147483648:i32`；
  - `0xffffffff` 打印为 `-1:i32`；
  - `$LED_LOW`（`0xFFFFFC60`）打印为 `-928:i32`。

### 2.2 符号命名空间与冲突改编（TV-NAME-03）

MiniC 源语言采用“对象命名空间 + 函数命名空间”双空间设计，允许全局对象与函数同名（如 `int f; int f(void){...}`）；而 TTAC 的模块级 `@name` 为单一命名空间。降级器采用如下确定性改编规则：

- 所有函数符号始终保持源名称 `@<func_name>`（确保 `@main`、`@interruptServer0`、`@interruptServer1` 及外部链接名与 ABI 完全一致）；
- 全局对象在模块内不存在同名函数时保持 `@<obj_name>`；若存在同名函数，则改编为 `@global.<obj_name>`。由于 `.` 在 TTAC `bare-name` 中合法而在 MiniC 源语言标识符中非法，改编结果与任何源标识符均不可能发生二次冲突。

---

## 3. AST 到规范化 TTAC 降级规则

### 3.1 形参局部对象化与数组形参例外（TV-NORM-02）

- **标量形参**（`char` -> `i8`、`short` -> `i16`、`int` -> `i32`）：函数开头声明同类型局部槽位 `local &p : T`，并在 `entry` 基本块起始处发出 `store.T %arg.p:T, &p:addr<T>`；函数体中对该形参的读写统一通过 `&p` 上的 `load/store` 完成。
- **数组形参**（`T a[N]`）：签名中直接降低为 `%arg.a:addr<T>`，**不**声明 `local &a`，下标访问直接使用 `indexaddr.T %arg.a:addr<T>, %idx:i32`（**TV-ADDR-01**），再次传给相容数组形参时直接转发 `%arg.a:addr<T>` 而不执行二次 `arraydecay`（**TV-ADDR-02**）。

### 3.2 求值顺序、窄类型转换与复合左值

1. **普通与 `$` 赋值语句**（MiniC v0.7 第 5.1 节）：始终先计算并固定左侧目标位置（如 `a[f()] = g();` 先调用 `f()` 并执行 `indexaddr`；`$dyn_addr = g();` 先执行 `load.i32 &dyn_addr`），再求值右侧表达式，最后执行必要的 `trunc.i32.i8/i16` 与 `store` / `volatile_store16`。
2. **前缀 `++` / `--`**：对复合左值（如 `++a[f()]`）只计算一次元素地址，随后依次执行 `load` -> 必要的 `sext` -> `add.i32`/`sub.i32 1:i32` -> 必要的 `trunc` -> `store`，并以写回后的新值（窄类型经 `sext` 提升回 `i32`）作为表达式结果。
3. **函数调用组**（**TV-CALL-02**）：严格按从左到右顺序完整计算全部实参（普通数组对象执行 `arraydecay.T`，窄标量实参执行 `trunc`），待所有实参值就绪后一次性连续发出 `param.1` .. `param.N` 并紧接 `call`，杜绝嵌套调用 `f(g(1), h(2))` 穿插打断 `param` 序列。

### 3.3 短路布尔求值与结构化控制流

- **分支模式**（`if`、`while` 条件）：
  - `A && B`：左支为真跳入新建的 `and.rhs.k` 求值右支，为假直接跳向 `false_label`；
  - `A || B`：左支为真直接跳向 `true_label`，为假跳入新建的 `or.rhs.k` 求值右支；
  - `!A`：直接交换 `true_label` 与 `false_label`；
  - 关系运算直接生成 `icmp.<pred>.i32` + `br`；其余 `i32` 表达式经 `truth.i32` 转为 `i1` 后 `br`。
- **值模式**（如 `x = (a && b)` 或算术子表达式）：为每次逻辑求值分配专用编译器局部槽位 `local &logic.k : i32`，在 `logic.true.m` / `logic.false.m` 分支分别写入 `1:i32` / `0:i32` 后 `jmp logic.end.m`，在汇合块通过 `load.i32 &logic.k:addr<i32>` 取出 `i32` 结果。**这保证了任何虚拟临时值 `%tN` 均不跨越基本块分叉汇合边界**。
- **`while` 循环**：前置块必须显式发出 `jmp while.cond.k`（不依赖文本相邻落入），循环体内通过循环目标栈把 `break` 映射为 `jmp while.end.k`、`continue` 映射为 `jmp while.cond.k`。

---

## 4. 三模式合法性验证器（`ttac_validate`）

验证器支持三种显式模式，并在编译流水线各阶段充当内部不变量守卫：

| 验证模式 | 适用阶段 | 关键差异约束 |
| --- | --- | --- |
| `TTAC_VALIDATE_MINIC_CANONICAL` | `ttac_lower` 刚结束 | 强制全部 `TV-*`，含 `TV-INIT-02`（全局必须 `zero`）、`TV-NORM-02`（标量 `%arg.*` 仅出现在 `entry` 初始化 `store`）与 `TV-NORM-03`（禁止窄整数 `zext.i8/i16.i32`） |
| `TTAC_VALIDATE_MINIC_OPTIMIZED` | `ttac_opt` 优化后 | 保持 `TV-INIT-02` 及全部通用结构/类型/调用/副作用规则，放宽 `TV-NORM-02` 以允许存储前向传播直接将 `%arg.*` 传入后续指令 |
| `TTAC_VALIDATE_GENERIC` | 通用 TTAC 模块检查 | 按 `TV-INIT-03` 允许标量全局常量初始化器（仍拒绝数组非零初始化）并允许通用 `zext.i8/i16.i32` |

对于 **TV-NAME-01**（虚拟临时值先定义后使用），验证器构造真实控制流图并迭代求解可达集与位向量支配集 `dom[B]`：同块内要求 `def_inst < use_inst`；跨可达基本块要求定义块严格支配使用块。

---

## 5. 五项机器无关局部优化（`ttac_opt`）

五项优化均通过命令行开关独立可控（`--opt=mem-forward,const-fold,copy-prop,cse,dce` 或 `--opt` / `-O1` 全开），共享函数级代表元替换表 `repl[]`：

1. **局部标量存储前向传播（`TTAC_OPT_MEM_FORWARD`）**：
   - 在单个基本块内跟踪局部标量对象 `&x` 的最新写入值（`store.T v, &x`）或首次读取结果（`load.T &x`），后续同块读取直接替换为已知值；
   - 遇到 `call` 或 `volatile_store16`（动态地址可能落入栈/RAM）时立即清空块内缓存，严格保守安全。
2. **精确 32 位补码常量折叠与代数/移位化简（`TTAC_OPT_CONST_FOLD`）**：
   - 使用无宿主未定义行为的 32 位位模式与 64 位有符号宽算术折叠算术、位运算、移位、比较、`truth`/`lnot` 与 `sext`/`zext`/`trunc`；
   - 对 `sdiv`/`srem` 严格跳过除数为 `0` 及 `-2147483648 / -1` 的情形；
   - 包含安全代数恒等式（`x + 0 -> x`、`x - x -> 0`、`x * 1 -> x`、`x * 0 -> 0`、`x & -1 -> x`、`x ^ x -> 0`、零移位化简、自比较化简）、正 2 的幂乘法强度削弱（`x * 2^k -> shl.i32 x, k:i32`，`1 <= k <= 30`）及常量条件分支化简（`br 1:i1/0:i1 -> jmp`）。
3. **复制传播（`TTAC_OPT_COPY_PROP`）**：
   - 将 `%d = copy.T v` 直接登记进函数代表元替换表 `repl[%d] = resolve(v)`，消除冗余中转临时值。
4. **带类型局部值编号公共子表达式消除（`TTAC_OPT_CSE`）**：
   - 在基本块内为已解析操作数分配值编号（VN），按 `(opcode, cmp_pred, src_type, op_type, res_type, VNs...)` 建立纯表达式表；
   - 支持交换律操作数编号排序归一化（`add`、`mul`、`and`、`or`、`xor`、`icmp.eq/ne`）及大小比较方向对偶归一化（`a > b` 归一化为 `b < a`，`a >= b` 归一化为 `b <= a`），并支持数组 `indexaddr` / `arraydecay` 纯地址表达式复用（如 `a[i] = a[i] + 1` 只计算一次元素地址）。
5. **副作用安全迭代死代码消除（`TTAC_OPT_DCE`）**：
   - 统计全函数存活指令的已解析使用计数，迭代剔除 `use_count == 0` 的可删除临时值定义指令，直至不动点；
   - **严格保持 `TV-EFFECT-03` 可观察边界**：绝不删除或合并 `volatile_load16`、`volatile_store16`、`call`、`store`、`param`、终结指令以及除数非常量安全的 `sdiv`/`srem`。

---

## 6. 命令行用法与构建验证

```bash
# 输出未优化的规范化 TTAC
./bin/minic --dump-ttac examples/semantic_demo.mc

# 启用全部五项机器无关优化并输出统计摘要与优化后 TTAC
./bin/minic --dump-ttac --opt --opt-stats examples/semantic_demo.mc

# 结合冻结的 Minisys-RV 端口目录按需开启单项或组合优化
./bin/minic --ports=docs/ports_minisys_rv.txt --dump-ttac --opt=const-fold,dce source.mc

# 在 WSL 或 Windows MSYS2 中运行 Debug + Release 全量回归测试
make -j4 test
```
