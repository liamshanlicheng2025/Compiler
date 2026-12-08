#include "codegen/codegen.h"

#include <iostream>
#include <sstream>

#include "codegen/asm_printer.h"
#include "codegen/frame.h"
#include "codegen/regalloc.h"

// ============================================================
// codegen 主流程：ll::Module → rv32im 汇编文本
//
// 翻译的不变量（全文件共享的"世界观"）：
//   1. 每个虚拟寄存器（%5 / %a / %x.addr）都在 FrameInfo 里有个家：
//      溢出槽（spillOff）或 alloca 槽（allocaOff）。指令间传值全靠栈，
//      物理寄存器 t0-t2 只是装卸临时工（t6 给 AsmPrinter 内部）。
//   2. 标签：IR 块名 → .L<函数名>_<块名>（sanitize 消毒）。
//   3. 函数入口：prologue（开帧、存 ra、把 a0-a7 存进参数溢出槽）；
//      出口：每条 Ret/RetVoid 处现打 epilogue（IR 里 ret 出现多次）。
//   4. 宽度纪律：Load/Store 的访存宽度跟指令 type.size() 走
//      （i1/i8=lbu/sb，i32/ptr=lw/sw）；寄存器-栈槽间搬运一律 4 字节
//      （溢出槽统一 4 字节，小整数高位语义无关）。
//
// 里程碑分工（docs/codegen-overview-and-plan.md §5）：
//   C1（本文件 TODO）：Alloca/Load/Store/算术/位/ICmp/ZExt/SExt/Trunc/
//                      Br/BrCond/Ret/RetVoid/Call
//   C2：字符串常量（.rodata + Global 取地址）、>8 参数压栈
//   C3：GEP（数组/struct 字段偏移，用 m.structLayouts）
//   C4：i64 双字（lo/hi 两个物理寄存器拼）
// ============================================================

namespace codegen {

namespace {

// IR 块名 → 汇编标签（函数内唯一，全文件不撞名）
std::string blockLabel(const std::string& fnName, const std::string& bbName) {
    return ".L" + AsmPrinter::sanitize(fnName) + "_" + AsmPrinter::sanitize(bbName);
}

// ---- epilogue：在每条 Ret/RetVoid 处现打 ----
// 伪代码：
//   out.emitLoad("ra", fi.raOffset, "sp", 4)          // 恢复返回地址
//   恢复 sp：fi.frameSize ∈ [-2048,2047] → addi sp, sp, frameSize
//            否则 → out.emitLoadImm("t0", frameSize) + add sp, sp, t0
//   out.instr("jr", "ra")
void emitEpilogue(AsmPrinter& out, const FrameInfo& fi) {
    // TODO(C1)：按上面伪代码实现
    (void)out; (void)fi;
}

// ---- 单条指令翻译 ----
// 每个分支对应 ll.h 里一个 OpCode；操作数位置约定见 ll.cpp 的 emit：
//   Load [ptr] / Store [值, 地址] / 二元 [l, r] / ICmp [l, r]+auxStr 谓词 /
//   ZExt,SExt,Trunc [v]，type=源类型，auxType=目标类型 /
//   Call args[0]=callee(Global)，args[1..]=实参 / Ret [value] /
//   Br labels[0] / BrCond [cond]+labels[then, else] / GEP [基址, 下标...]
void emitInstr(const ll::Instr& in, const ll::Function& f, const ll::Module& m,
               const FrameInfo& fi, RegAlloc& ra, AsmPrinter& out) {
    using Op = ll::OpCode;
    switch (in.op) {

    case Op::Comment:
        // 翻译期注释，方便对照 IR 调试：out.comment(in.auxStr)
        break;

    case Op::Alloca:
        // 不产生任何指令：槽位在 layoutFrame 已排好，
        // 用到该寄存器时由 RegAlloc::loadAllocaAddr 现算地址
        break;

    case Op::Load:
        // 伪代码：
        //   ra.loadOp(in.operands[0], "t1")          // t1 = 地址
        //   out.emitLoad("t0", 0, "t1", in.type.size())
        //      // 宽度跟 type：i1/i8→lbu，i32/ptr→lw（i64 → C4 拆两条）
        //   ra.storeReg(in.result.text, "t0")
        break;

    case Op::Store:
        // 伪代码：
        //   ra.loadOp(in.operands[0], "t0")          // t0 = 值
        //   ra.loadOp(in.operands[1], "t1")          // t1 = 地址
        //   out.emitStore("t0", 0, "t1", in.type.size())
        break;

    case Op::Add: case Op::Sub: case Op::Mul:
    case Op::SDiv: case Op::UDiv: case Op::SRem: case Op::URem:
    case Op::And: case Op::Or: case Op::Xor:
    case Op::Shl: case Op::AShr: case Op::LShr: {
        // 伪代码（全部同一模式，只是助记符映射）：
        //   ra.loadOp(in.operands[0], "t0")
        //   ra.loadOp(in.operands[1], "t1")
        //   out.instr(助记符, "t0, t0, t1")
        //   ra.storeReg(in.result.text, "t0")
        // 助记符映射表（LLVM → rv32，ISA 手册 M 扩展）：
        //   Add→add  Sub→sub  Mul→mul  SDiv→div  UDiv→divu
        //   SRem→rem URem→remu And→and Or→or    Xor→xor
        //   Shl→sll  AShr→sra  LShr→srl
        // 语义核对（都一致，放心直译）：
        //   - div/rem 都是向零取整；RISC-V 除零=商全1/余=被除数不 trap，
        //     与 clang -O0 直发 div 行为一致（LLVM 里除零是 UB，不管）；
        //   - 移位：硬件自动取移位量低 5 位，IR 阶段已做过计数掩码，双保险；
        //   - 加减乘溢出都是回绕，一致。
        // ★ type 是 i64 时走 C4 双字序列，这里先 abort 占位。
        break;
    }

    case Op::ICmp: {
        // 伪代码：
        //   ra.loadOp(in.operands[0], "t0")
        //   ra.loadOp(in.operands[1], "t1")
        //   按 in.auxStr（谓词）展开成 1-2 条 rv32 指令，结果 0/1 放 t0：
        //     "eq"  → xor t0, t0, t1 ; seqz t0, t0      （异或为 0 → 1）
        //     "ne"  → xor t0, t0, t1 ; snez t0, t0
        //     "slt" → slt t0, t0, t1
        //     "sgt" → slt t0, t1, t0                    （换位）
        //     "sle" → slt t0, t1, t0 ; seqz t0, t0      （≤ = 非大于）
        //     "sge" → slt t0, t0, t1 ; seqz t0, t0      （≥ = 非小于）
        //     "ult" → sltu t0, t0, t1
        //     "ugt" → sltu t0, t1, t0
        //     "ule" → sltu t0, t1, t0 ; seqz t0, t0
        //     "uge" → sltu t0, t0, t1 ; seqz t0, t0
        //   ra.storeReg(in.result.text, "t0")
        // （结果类型是 i1，但溢出槽统一 4 字节，0/1 存进去即可）
        break;
    }

    case Op::ZExt:
        // 伪代码：我们的槽统一 4 字节，i1/i8 的值本来就以 0..N 存着——
        // zext 就是一次"值搬家"：
        //   ra.loadOp(in.operands[0], "t0")
        //   ra.storeReg(in.result.text, "t0")
        break;

    case Op::SExt:
        // 伪代码：i32 以下同理搬家；源是 i8 且要看符号时（C1 遇不到，
        // IR 阶段 bool→i32 用 zext）先 abort 占位。
        // i32→i64 是 C4 的活。
        break;

    case Op::Trunc:
        // 伪代码：保留低 8 位（目标 i8）或低 1 位（目标 i1）再搬家：
        //   ra.loadOp(in.operands[0], "t0")
        //   目标 i8 → andi t0, t0, 0xff；目标 i1 → andi t0, t0, 1
        //   ra.storeReg(in.result.text, "t0")
        // （掩码按 in.auxType 的 size() 决定：1 字节→0xff；i1 用 kind 判断）
        break;

    case Op::Br:
        // 伪代码：out.instr("j", blockLabel(f.name, in.labels[0]))
        break;

    case Op::BrCond:
        // 伪代码：
        //   ra.loadOp(in.operands[0], "t0")                 // cond 是 i1，值 0/1
        //   out.instr("bnez", "t0, " + blockLabel(f.name, in.labels[0]))
        //   out.instr("j", blockLabel(f.name, in.labels[1]))
        break;

    case Op::Ret:
        // 伪代码：
        //   ra.loadOp(in.operands[0], "t0")   // 返回值（i64 → C4 装进 a0/a1 对）
        //   out.instr("mv", "a0, t0")
        //   emitEpilogue(out, fi)
        break;

    case Op::RetVoid:
        // 伪代码：emitEpilogue(out, fi)
        // （main 的返回已在 IR 阶段落成 ret i32 0，不会走到这里）
        break;

    case Op::Call: {
        // 伪代码：
        //   1. callee = in.args[0].second.text（可能带 '@' 前缀，strip 掉）
        //      特例：callee == "llvm.memcpy.p0.p0.i32" → 改用 "memcpy"
        //      （REIMU libc 提供；前 3 个实参原样传，第 4 个 i1 对齐参数丢弃）
        //   2. 逐个求实参 args[1..]：
        //      ra.loadOp(args[i].second, "t0")
        //      out.emitStore("t0", fi.callArgOff + 4*(i-1), "sp", 4)
        //      ——先全摆进帧内暂存区，避免装载过程覆盖还没读的 a 寄存器
        //   3. 统一装参：for i in 0..n-1:
        //      out.emitLoad("a"+to_string(i), fi.callArgOff + 4*i, "sp", 4)
        //      （超过 8 个参数：TODO(C2) 压栈传参，先 abort 占位）
        //   4. out.instr("call", AsmPrinter::sanitize(callee))
        //   5. in.result.text 非空 → ra.storeReg(in.result.text, "a0")
        //      （storeReg 的实现是 emitStore(tmp=src...)，注意它的参数顺序：
        //       这里把 "a0" 当 tmp 传进去即可，记得确认 storeReg 没假设 t 寄存器）
        //      （i64 返回 → C4：a0=lo 存低槽，a1=hi 存高槽）
        break;
    }

    case Op::GEP:
        // TODO(C3)——伪代码预告：
        //   auxType 是容器类型：
        //     Array：地址 = 基址 + idx * elem.size()（idx 是操作数[1]，
        //            可能是 Imm 或 Reg；Reg 时用 mul 或移位算）
        //     Struct：地址 = 基址 + m.structLayouts.at(structName)
        //            .fieldOffsets[idx]（idx 一定是 Imm；操作数序列是
        //            [基址, 0, idx]，首索引 0 是 LLVM 惯例，跳过）
        //   结果（地址）存溢出槽：它是个指针"值"，不是 alloca 槽
        // 先 abort 占位。
        break;
    }
    (void)f; (void)m; (void)fi; (void)ra; (void)out;
}

// ---- 单函数翻译 ----
void emitFunction(const ll::Function& f, const ll::Module& m, AsmPrinter& out) {
    FrameInfo fi = layoutFrame(f, m);
    RegAlloc ra(fi, out);

    // 伪代码（C1）：
    //   1. out.globl(f.name); out.label(AsmPrinter::sanitize(f.name))
    //   2. prologue：
    //      开帧：frameSize ∈ [-2048,2047] → addi sp, sp, -frameSize
    //            否则 → out.emitLoadImm("t0", frameSize) + sub sp, sp, t0
    //      out.emitStore("ra", fi.raOffset, "sp", 4)
    //      参数落槽：for i < f.params.size()（且 i < 8）：
    //        out.emitStore("a"+to_string(i), fi.spillOff.at(params[i].second), "sp", 4)
    //        （参数名在 IR 里是寄存器，entry 块的 store 会把它读走）
    //   3. 逐块：
    //      for (bb : f.blocks)：
    //        out.label(blockLabel(f.name, bb.name))
    //        for (instr : bb.instrs)：emitInstr(instr, f, m, fi, ra, out)

    // TODO(C1)：按上面伪代码实现。骨架先保证结构在：
    out.globl(f.name);
    out.label(AsmPrinter::sanitize(f.name));
    for (const auto& bb : f.blocks) {
        out.label(blockLabel(f.name, bb.name));
        for (const auto& instr : bb.instrs) {
            emitInstr(instr, f, m, fi, ra, out);
        }
    }
}

} // namespace

std::string emitAsm(const ll::Module& m) {
    AsmPrinter out;
    out.comment("Rx compiler: rv32im assembly (REIMU)");

    // TODO(C2)：字符串常量
    //   for (auto& [name, content] : m.globals)：
    //     out.section(".rodata")
    //     out.label(AsmPrinter::sanitize(name))   // "@.str.0" → "__str_0"
    //     out.asciz(content)                      // content 是原始字节串
    //   然后 out.section(".text") 再进函数区

    out.section(".text");
    for (const ll::Function& f : m.functions) emitFunction(f, m, out);
    return out.str();
}

} // namespace codegen
