# Codegen 阶段总览与计划（ll::Module → RISC-V 汇编）

> 前置阅读：`docs/ir-overview-and-plan.md`（IR 怎么建出来的）、
> `docs/llvm-ir-basics.md`（LLVM IR 语法）。本文是第 5 阶段的开工文档。
>
> 当前状态：IR 阶段已完成（OJ IR 套件 60/60），`config.mk` 里 CODEGEN 还是
> 过渡方案（`--emit-llvm` 接 clang 落汇编）。本阶段的目标就是把这个
> 过渡方案替换成**我们自己写的后端**，为最后的 Optimize 阶段留出接口。

---

## 1. 这一阶段到底要做什么

一句话：**把 `ll::Module` 对象树翻译成 rv32im 汇编文本**，替换掉现在
config.mk 里借 clang 的那一步。

```
源程序 → ANTLR → AST → Semantic → IRGenerator → ll::Module（对象树）
                                              ↓
        现在：Module.emit() 打印 .ll → clang → .s     ← 过渡，要拆掉
        目标：Module → 我们的 Codegen → .s            ← 本阶段
```

验收标准：

- `./compiler --emit-asm foo.rx -o foo.s` 输出合法汇编；
- 汇编能被 **REIMU** 汇编器接受（伪指令白名单，见 §5）；
- `scripts/regress_codegen.py` 的 60 个官方测试点**走我们自己的后端**
  依然 60/60（不许再经过 clang）；
- 语义 239/239 不受影响（不碰前面的阶段）。

## 2. IR 阶段为我们提供了什么、怎么调用

### 2.1 接口：一棵完整的对象树，不是文本

`src/main.cpp` 里 IR 阶段的调用方式（`--emit-llvm` 分支）：

```cpp
IRGenerator irgen(symtab, checker.exprTypes());
std::string ir = irgen.run(ast);            // .ll 文本（CLI / clang 用）
const ll::Module& m = irgen.module();       // ★ 对象树，codegen 的入口
```

Codegen **只走 `module()` 这条通道**，全程不 parse 任何文本（这正是当初
助教要求做 ll 库的原因）。`.ll` 文本仍保留，只用于调试和 golden 对比。

### 2.2 对象树结构（`src/ir/ll.h`）

```
ll::Module
├── header          vector<string>   顶格行原文（target / declare / %struct 定义）
├── globals         vector<(名字, 内容)>   字符串常量 @.str.N
└── functions       vector<Function>（含 IR 阶段合成的 @rx.clone.* / @rx.eq.*
                                   和 i64 除法 libcall 实现，一视同仁地翻译）
    └── Function
        ├── retType / name / params[(Type, 名字)]
        └── blocks: vector<BasicBlock>{ name, instrs }
            └── Instr { op: OpCode, result: Value, type: Type,
                        auxStr(icmp谓词), auxType, operands, labels,
                        args[(Type, Value)](Call 专用，首元素是 callee) }
```

叶子全是结构化的：

- **`Value` 三态**：`Reg(%5)` / `Imm(42)` / `Global(@.str.0)`，按 `kind`
  分派。`Imm` 可用 `immValue()` 取数值。
- **`Type`**：枚举 kind（Void/I1/I8/I32/I64/F32/F64/Ptr/Array/Struct）+
  `size()`（字节数，数组已递归算好）。**Struct 的 `structBytes` 是 -1
  （未定）**，布局要我们自己建表（见 §3 的"接口补一块"）。
- **`OpCode` 全集**（翻译工作量清单，共 24 种）：

  | 类别 | OpCode |
  |---|---|
  | 内存 | Alloca, Load, Store, GEP |
  | 算术 | Add, Sub, Mul, SDiv, UDiv, SRem, URem |
  | 位运算 | And, Or, Xor, Shl, AShr, LShr |
  | 比较 | ICmp（auxStr = eq/ne/slt/sle/sgt/sge/ult/...） |
  | 类型转换 | ZExt, SExt, Trunc |
  | 控制流 | Br, BrCond, Ret, RetVoid |
  | 调用 | Call（args 首元素 = callee Global） |
  | 其他 | Comment（伪指令，直接跳过） |

### 2.3 IR 的几个既定约定（codegen 直接依赖）

- **寄存器编号**：`%0 %1 ...` 函数内连续，按打印顺序递增；无名寄存器
  就是值编号，可以直接当索引用（建 `%N → 栈槽` 映射时按编号数组即可）。
- **聚合体"值 = 地址"**：struct/数组的"值"统一是它的地址指针；
  标量（含 Box）按值传递。返回聚合体的函数走 **sret**：隐藏首参数是
  调用方 alloca 好的槽位指针，被调方往里拷贝后 `ret void`。
- **alloca 密集**：IR 是 `alloca + load/store` 风格（每个局部变量一个
  栈槽），这对朴素寄存器分配是好消息——几乎不用做活性分析也能正确。
- **i64 除/余已化解**：IR 阶段在模块末尾注入了 i64 除法/取余的 IR 实现
  （位移减法），它们就是普通 `Function`，codegen 不用特殊处理；
  **i64 的加/减/乘/比较/移位仍是 OpCode 级指令**，要我们拆成两个 32 位
  寄存器对来处理（rv32 没有 64 位指令）。
- **`llvm.memcpy.p0.p0.i32` intrinsic**：聚合体拷贝发的是这个 call，
  codegen 识别后转成 `call @memcpy`（REIMU 的 libc 提供 memcpy）或
  内联按字拷贝循环。
- **`@rx_alloc`**：内建分配函数，runtime.s 里已有（= malloc 尾调用
  包装），当普通外部符号 call 即可。

### 2.4 接口要补的一块：struct 布局表

`ll::Type::structBytes = -1`，而 codegen 翻译 GEP/alloca 时必须知道
struct 每个字段的**字节偏移**和总大小。现在布局计算逻辑
（`sizeOfType/alignOfType`，rv32 ilp32：i32/ptr 4 字节、i64 8 字节、
struct 按最大对齐排）在 `IRGenerator` 私有方法里。

**计划**：给 `ll::Module` 加一个结构化字段：

```cpp
// 结构体布局表：名字 → (总字节数, 对齐, 字段偏移表[按声明序])
std::unordered_map<std::string, StructLayout> structLayouts;
```

IR 阶段在 `visit(StructDef)` 时顺手填好（字段列表就在 AST 里）。
这样 codegen 拿到 `Module` 就万事俱备，`Type::structBytes` 那个 -1
也可以顺手填掉。这是开工后第一件事，改动小、不动任何逻辑。

## 3. Codegen 要产出什么

一个 `.s` 文本文件，约束来自运行环境 **REIMU**（评测机模拟器，源码在
`/tmp/rx-compiler-tpl/vendor/REIMU`）：

- **伪指令白名单**：只认 `.section(data/bss/text/rodata)`、`.align`/
  `.p2align`、`.byte`、`.word`、`.asciz`、`.zero`、`.globl`。
  **禁止** `.comm`、`.zero` 超过 1MB（IR 阶段那次 60 个全 RE 就是这个
  原因）、`.file`、`.cfi_*` 等 clang 输出惯例全部不许出现。
- **指令集**：rv32im（整数 + 乘除），ilp32 ABI（i32/ptr = 4 字节）。
- **调用约定**（跟着 clang/ABI 走）：参数 `a0–a7`，超量压栈；返回值
  `a0`；`ra` 返回地址；`s0` 当帧指针可选；caller-saved 寄存器
  跨 call 要自己保护。
- **栈**：REIMU 默认栈只有 **32KB**。我们的 IR 是 alloca 密集型，栈帧
  偏大——大帧测试点（如 comprehensive-large-frame）是已知风险点，
  栈帧布局要尽量紧凑（alloca 槽可以复用的话后续优化阶段再回收）。
- **入口**：符号 `main`；死循环/panic 用 `jr zero` 之类（REIMU 连
  `unimp` 都不能汇编）。
- **外部符号**：`rx_alloc`、`memcpy` 等由 runtime.s（BUILD 里 cp 的
  那份）/ REIMU libc 提供，直接 `call`/`tail`。

## 4. 文件划分

新建 `src/codegen/`，建议 4 个文件（规模预计 1500–2500 行，和 ll 库
相当，比助教说的"两三千行简易 llvm 库"量级一致）：

```
src/codegen/
├── codegen.h / .cpp      入口：遍历 Module/Function/BasicBlock，
│                         驱动指令选择；组装栈帧；输出前做 prologue/
│                         epilogue。对外暴露：
│                         std::string emitAsm(const ll::Module&)
├── frame.h / .cpp        栈帧布局：扫一遍函数的所有 Alloca + 为每个
│                         %N 寄存器分配溢出槽 → 总帧大小 + 偏移表；
│                         负责 ra/s0 保存、按对齐取整。
├── regalloc.h / .cpp     朴素寄存器分配 v1：所有值溢出到栈，每条指令
│                         用 t0–t2 临时装载/写回（先保证正确）；
│                         预留 v2 线性扫描接口（Optimize 阶段用）。
└── asm_printer.h / .cpp  RISC-V 指令的格式化输出（唯一懂 REIMU
                          白名单的地方）：add/lw/sw/jal/label 等
                          行打印，集中管理缩进与注释。
```

`main.cpp` 加 `--emit-asm` 开关：`--emit-llvm` 走到 Module 之后，不
`emit()`，改调 `codegen::emitAsm(irgen.module())`。

`config.mk` 的 CODEGEN 切换为：

```
CODEGEN = ./compiler --emit-asm {source} -o {output}
```

（clang 那行退役，`.ll` 只在调试时单独 `--emit-llvm` 拿。）

## 5. 里程碑 / checkpoint

| 里程碑 | 内容 | 验收 |
|---|---|---|
| **C0 接口补齐** | Module 加 structLayouts；IR 端填布局；main 加 `--emit-asm` 开关直通空后端（输出空 .s） | 构建绿；`--emit-asm` 能跑通管线 |
| **C1 最小直通** | 标量整数函数：`alloca/load/store/add/sub/mul/sdiv/srem/icmp/br/brcond/ret/call`，朴素栈帧+溢出槽 | 手写 3 个小 .rx（算术、if、循环）→ 自写后端汇编，ravel 跑出正确结果；与 clang 输出对照 |
| **C2 控制流与调用完整** | 多参数调用、sret、字符串常量（rodata + @.str.N）、`&&/||` 已落地的分支结构、ZExt/SExt/Trunc | 跑通 codegen 套件里前 ~30 个不含容器/聚合体的点 |
| **C3 聚合体与内存** | GEP（数组/struct，靠布局表算偏移）、聚合体拷贝（memcpy/lib 化）、数组/struct 传参返回 | 套件中含 struct/数组/字段/下标的点过 |
| **C4 容器与 i64** | Vec/Box 相关 call（rx_alloc/memcpy/合成 clone/eq 函数——都是普通 call）、i64 加减乘比移位拆双字 | 套件 60/60（走自写后端，替换 regress_codegen.py 的 clang 步骤） |
| **C5 收尾** | config.mk 切 CODEGEN；REIMU 白名单 lint 脚本/检查；文档更新 | OJ codegen 套件 60/60（真机 REIMU 验证） |

每个 checkpoint 都跑双回归：`scripts/regress_rx.py`（语义 239）+
`scripts/regress_codegen.py`（60）。**回归运行期间绝不 rebuild**
（之前 Text file busy 污染结果的教训）。

## 6. 风险与注意事项

1. **栈 32KB**：朴素溢出方案每个 `%N` 一个 4 字节槽，千级寄存器的函数
   帧会到几十 KB。C1 先正确，C4/C5 若大帧点 RE，做槽位复用
   （同编号寄存器重用）或压缩未用槽。
2. **i64 双字拆分**：add/sub 要处理进位（sltu 取进位），mul 用
   32×32→64 部分积，icmp 分 hi/lo 比较。是最容易出 silent bug 的地方，
   每个操作配一个手写小测试。
3. **GEP 索引语义**：`GEP(container, ptr, indices)`——Array 的 indices
   是 [i]（元素），Struct 是 [0, fieldIdx]（LLVM 惯例首索引 0）。布局表
   按字段声明序给偏移，乘 elem size 用移位/乘法。
4. **字符串常量**：`@.str.N` 放 `.section .rodata`，`.asciz`；GEP 取
   地址时 la 伪指令 REIMU 不认——用 `lui+addi` 取地址（pc 无关，
   REIMU 内存布局固定，直接绝对地址 lui/addi 即可，clang -O0 也是
   这么做的）。
5. **对齐**：REIMU 查内存对齐（ravel 不查，之前 Box 克隆 bug 就是
   REIMU 暴露的）。lw/sw 必须 4 字节对齐——帧内偏移全按 4 取整，
   i64 槽 8 字节对齐。
6. **不动 IR 阶段逻辑**：本阶段只在 IR 端加"填布局表"这一个动作，
   其余全部新增在 `src/codegen/`。语义/IR 回归必须全程保持绿。

## 7. 与后续 Optimize 阶段的关系

官方仓库还有 optimization/ 目录（最后一个阶段）。我们现在做的两个
决定是为它留口子：

- `regalloc` 是独立文件：v1 朴素溢出先保正确，v2 线性扫描替换时不
  动 codegen 主流程；
- ll 对象树保留全部结构化信息，优化 pass（常量折叠、死代码消除等）
  可以在 `ll::Module` 上做，不必降到汇编层。

先把 Codegen 正确性做到 60/60，再谈优化。
