# IR → RISC-V 汇编转换规则（codegen 翻译规范）

> 本文是 `src/codegen/` 的翻译规则总表：ll::Module 对象树里的每种构造，
> 落到 `.s` 文本上长什么样。规则依据：RISC-V Unprivileged ISA（rv32i+M）、
> RISC-V psABI（ilp32 调用约定）、REIMU 汇编器白名单。
> 配套：`docs/codegen-overview-and-plan.md`（阶段划分）、`docs/llvm-ir-basics.md`。

---

## 0. 全局世界观（所有规则的前提）

| 概念 | 规则 |
|---|---|
| 虚拟寄存器 `%N` / `%name` | 不住物理寄存器，每个都在栈上有一个**溢出槽**（4 字节；i64 8 字节，C4）。指令间传值全靠栈 |
| 物理寄存器 | `t0–t2` 是装卸临时工（单条指令翻译内部使用）；`t6` 保留给 AsmPrinter 内部（大偏移寻址）；`a0–a7` 只在 call 边界和返回值处出现 |
| alloca 结果 | **没有溢出槽**。它的"值"= 槽地址本身，用到时 `addi t, sp, off` 现算 |
| 立即数 | `li`；超 ±2047 自动 `lui+addi`（AsmPrinter::emitLoadImm 统一处理） |
| 标签 | IR 块名 `if.then.1` → `.L<函数名>_<块名>`，字符消毒只留 `[A-Za-z0-9_]` |
| 访存宽度 | 跟 IR 指令的 `type.size()` 走：1 字节 `lbu/sb`，4 字节 `lw/sw`。溢出槽间搬运一律 4 字节 |

## 1. 文件结构

```
# 注释头
.section .rodata                ← C2：有字符串常量才出现
__str_0:
    .asciz "hello"
.section .text
.globl main
main:
.Lmain_entry:
    ...函数体...
```

- 字符串常量 `m.globals` 里的 `@.str.N` → sanitize 后的标签 + `.asciz`（原始字节，不可打印字符转八进制 `\ooo`）；
- 每个 `ll::Function` → 一个 `.globl` + 函数标签 + 一串块标签；
- `m.header`（target/declare 行）**不翻译**——那是给 clang 看的。

## 2. 栈帧（frame.cpp 的布局规则）

```
高地址 ┌────────────────────────┐
      │ ra 保存槽（4B）          │  raOffset
      ├────────────────────────┤
      │ 调用参数暂存区（32B）     │  callArgOff，8 个 4B 槽
      ├────────────────────────┤
      │ alloca 槽区             │  allocaOff，对齐大的先放
      ├────────────────────────┤
      │ 溢出槽区                │  spillOff，每个结果寄存器一个
低地址 └────────────────────────┘  ← sp（开帧后）
```

- 槽大小/对齐：i1/i8 = 1B（标量 alloca 槽统一占位 4B，load/store 宽度决定读写几个字节）；i32/ptr = 4B；i64 = 8B 对齐 8；Array = `type.size()`；Struct = 查 `m.structLayouts`；
- **数组/struct 的 alloca 必须按真实大小**（GEP 按真实偏移寻址）；
- `frameSize` 向上取整到 16（psABI：call 时 sp 须 16 对齐）；
- REIMU 栈 32KB：frameSize 超 ~28KB 打 warning（暂不死）。

## 3. 函数级模板

### prologue（函数入口处一次）

```asm
func:
    addi sp, sp, -frameSize        # 超 2047 → li t0, frameSize; sub sp, sp, t0
    sw   ra, raOffset(sp)
    sw   a0, spillOff[param0](sp)  # 每个参数（最多 a0-a7）落自己的溢出槽
    sw   a1, spillOff[param1](sp)
```

sret 的隐藏 ptr 参数、self 参数都按普通参数处理——IR 层已经把它们排进 `f.params` 了。

### epilogue（每条 ret 处现打）

```asm
    lw   ra, raOffset(sp)
    addi sp, sp, frameSize
    jr   ra
```

## 4. 逐 OpCode 转换表

统一模式：操作数 `loadOp` 进 t0/t1 → 一条 rv32 指令 → 结果 `storeReg` 回溢出槽。

### Alloca

**不产生指令**。槽位在 layoutFrame 阶段排好；用到该寄存器当指针时由 `loadAllocaAddr` 现算 `addi t, sp, off`。

### Load `%r = load ty, ptr %p`

```asm
    <loadOp %p → t1>               # t1 = 地址（alloca→addi 现算；指针变量→lw）
    lbu/lw t0, 0(t1)               # 宽度 = ty.size()：1→lbu，4→lw
    sw   t0, spillOff[%r](sp)
```

### Store `store ty %v, ptr %p`

```asm
    <loadOp %v → t0>               # t0 = 值
    <loadOp %p → t1>               # t1 = 地址
    sb/sw  t0, 0(t1)
```

### 二元运算 `%r = op ty %l, %r2`

| OpCode | rv32 | 备注 |
|---|---|---|
| Add / Sub | `add` / `sub` | 溢出回绕，语义一致 |
| Mul | `mul` | 低 32 位，一致 |
| SDiv / SRem | `div` / `rem` | 都向零取整；RISC-V 除零=商全1/余=被除数不 trap，与 clang -O0 行为一致（LLVM 语义是 UB） |
| UDiv / URem | `divu` / `remu` | |
| And / Or / Xor | `and` / `or` / `xor` | |
| Shl / AShr / LShr | `sll` / `sra` / `srl` | 硬件取移位量低 5 位；IR 已做计数掩码，双保险 |

模板：

```asm
    <loadOp %l → t0>
    <loadOp %r2 → t1>
    op   t0, t0, t1
    sw   t0, spillOff[%r](sp)
```

### ICmp `%r = icmp pred ty %l, %r2`（结果 0/1）

| 谓词 | 展开 |
|---|---|
| eq | `xor t0,t0,t1` + `seqz t0,t0` |
| ne | `xor t0,t0,t1` + `snez t0,t0` |
| slt | `slt t0,t0,t1` |
| sgt | `slt t0,t1,t0` |
| sle | `slt t0,t1,t0` + `seqz t0,t0` |
| sge | `slt t0,t0,t1` + `seqz t0,t0` |
| ult/ugt/ule/uge | 同上，`slt` 换 `sltu` |

### ZExt / SExt（i32 以下）

槽统一 4 字节，小整数值不变——就是一次"值搬家"：

```asm
    <loadOp %v → t0>
    sw   t0, spillOff[%r](sp)
```

（i32→i64 的 sext 是 C4 的双字活。）

### Trunc `%r = trunc i32 %v to i8/i1`

```asm
    <loadOp %v → t0>
    andi t0, t0, 0xff              # 目标 i8；目标 i1 用 0x1
    sw   t0, spillOff[%r](sp)
```

### Br / BrCond

```asm
    j    .L<fn>_<target>                       # Br
    <loadOp %cond → t0>                        # BrCond：cond 是 i1，值 0/1
    bnez t0, .L<fn>_<then>
    j    .L<fn>_<else>
```

### Ret / RetVoid

```asm
    <loadOp %v → t0>
    mv   a0, t0
    <epilogue>
```

RetVoid 直接 epilogue（main 的返回已被 IR 落成 `ret i32 0`）。

### Call（含 sret、内建函数）

```
callee = args[0]（Global，strip '@'）
特例：llvm.memcpy.p0.p0.i32 → call memcpy（前 3 参原样，第 4 个 i1 丢弃）
```

```asm
    # 第 1 步：实参逐个求值 → 帧内暂存区（避免装载时覆盖 a 寄存器）
    <loadOp arg1 → t0>
    sw   t0, callArgOff+0(sp)
    <loadOp arg2 → t0>
    sw   t0, callArgOff+4(sp)
    ...
    # 第 2 步：统一装进 a0-a7
    lw   a0, callArgOff+0(sp)
    lw   a1, callArgOff+4(sp)
    ...
    # 第 3 步：调用 + 取回结果
    call callee
    sw   a0, spillOff[%r](sp)      # void 调用无此步
```

- 超过 8 个参数 → 压栈传参（C2）；
- 聚合体参数/返回在 IR 层已是 ptr（值=地址约定 + sret 隐藏首参），这里看到的是普通标量 call，**不需要特殊处理**；
- `rx_alloc`、合成的 `@rx.clone.*`/`@rx.eq.*`、i64 除法 libcall 都是普通函数，一视同仁。

### GEP（C3 预告）

```asm
# Array：地址 = 基址 + idx * elem.size()
#   Imm 下标 → li 算出偏移再 add；Reg 下标 → mul（或移位）后 add
# Struct：地址 = 基址 + structLayouts[structName].fieldOffsets[idx]
#   （操作数序列 [基址, 0, idx]，首索引 0 是 LLVM 惯例，跳过）
```

结果是地址"值"，存**溢出槽**（不是 alloca 槽）。

## 5. 值的三态装载（regalloc 规则）

| Value | loadOp 展开 |
|---|---|
| Imm | `li t, v`（超范围自动 `lui+addi`） |
| Reg 且在 allocaOff | `addi t, sp, off`（alloca 的值=地址本身） |
| Reg 且在 spillOff | `lw t, off(sp)` |
| Global | C2：字符串常量取地址（`lui+addi` 绝对寻址，REIMU 不认 `%hi/%lo` 就走固定地址方案）；callee 不走 loadOp |

三态都没命中 = 编译器内部 bug，stderr 打印名字后 abort（宁早炸，不生成错汇编）。

## 6. REIMU 输出约束清单

- 伪指令只用：`.section`（text/rodata）、`.globl`、`.asciz`（`.byte/.word/.align` 备用）；
- 禁：`.comm`、`.zero >1MB`、`.cfi_*`、`.file`、`.size`、`.type`；
- 不用 `la`（取地址 `lui+addi`）；`li/j/jr/mv/call` 伪指令可用（runtime.s 已验证 `tail` 可用）；
- 标签字符：`[A-Za-z0-9_]`，函数内块标签前缀 `.L<fn>_`；
- `lw/sw` 地址 4 字节对齐（REIMU 检查，ravel 不查——本地跑过不等于 OJ 过）；
- 外部符号 `memcpy/rx_alloc/puts/...` 直接 `call`，由 runtime.s / REIMU libc 解析。

## 7. 对拍验收法

```bash
./compiler --emit-asm t.rx -o ours.s     # 我们的后端
./compiler --emit-llvm t.rx -o t.ll
clang -S -x ir --target=riscv32-unknown-none-elf -march=rv32im \
      -mabi=ilp32 -O0 -mllvm -riscv-no-aliases t.ll -o clang.s
ravel ours.s runtime.s  > ours.out       # 行为对比，不是文本对比
ravel clang.s runtime.s > clang.out
diff ours.out clang.out                  # 必须无差异
```

两边汇编文本必然不同（寄存器分配策略不同），**程序行为必须逐字节一致**。
