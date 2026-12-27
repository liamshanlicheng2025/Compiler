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
//   C1 已完成：Alloca/Load/Store/算术/位/ICmp/ZExt/Trunc/Br/BrCond/Ret/Call
//   C2：字符串常量（.rodata + Global 取地址）、>8 参数压栈
//   C3：GEP（数组/struct 字段偏移，用 m.structLayouts）
//   C4：i64 双字（lo/hi 两个物理寄存器拼）
// ============================================================

namespace codegen {

namespace {
static int llTypeSize(const ll::Type& t, const ll::Module& m) {
    return t.kind == ll::Type::Kind::Struct
        ? m.structLayouts.at(t.structName).bytes : t.size();
}

// IR 块名 → 汇编标签（函数内唯一，全文件不撞名）
std::string blockLabel(const std::string& fnName, const std::string& bbName) {
    return ".L" + AsmPrinter::sanitize(fnName) + "_" + AsmPrinter::sanitize(bbName);
}

// epilogue：在每条 Ret/RetVoid 处现打——恢复 ra、收帧、jr ra。
// frameSize 超 12 位立即数范围时降级为 li+add
void emitEpilogue(AsmPrinter& out, const FrameInfo& fi) {
    out.emitLoad("ra", fi.raOffset, "sp", 4);
    if (fi.frameSize <= 2047) {
        out.instr("addi", "sp, sp, " + std::to_string(fi.frameSize));
    } else {
        out.emitLoadImm("t0", fi.frameSize);
        out.instr("add", "sp, sp, t0");
    }
    out.instr("jr", "ra");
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
            // t1=地址 → 按 type 宽度加载到 t0 → 存回结果溢出槽
            ra.loadOp(in.operands[0], "t1");
            out.emitLoad("t0", 0, "t1", in.type.size());
            ra.storeReg(in.result.text, "t0");
            break;

        case Op::Store:
            // t0=值，t1=地址 → 按 type 宽度存
            ra.loadOp(in.operands[0], "t0");
            ra.loadOp(in.operands[1], "t1");
            out.emitStore("t0", 0, "t1", in.type.size());
            break;

        case Op::Add: case Op::Sub: case Op::Mul:
        case Op::SDiv: case Op::UDiv: case Op::SRem: case Op::URem:
        case Op::And: case Op::Or: case Op::Xor:
        case Op::Shl: case Op::AShr: case Op::LShr: {
            // 整数二元运算：loadOp 两操作数 → 一条 rv32 指令 → 存回。
            // 语义全部与 LLVM 一致：div/rem 同向零取整（RISC-V 除零不 trap，
            // 与 clang -O0 直发 div 行为相同）；移位硬件自动取计数低 5 位
            // （IR 阶段已做掩码，双保险）；加减乘溢出回绕。
            if (in.type.kind == ll::Type::Kind::I64) {
                std::cerr << "codegen: i64 binary op not supported yet (C4)\n";
                std::abort();
            }
            const char* mnemonic = nullptr;
            switch (in.op) {   // LLVM → rv32（M 扩展提供乘除）
                case Op::Add:  mnemonic = "add";  break;
                case Op::Sub:  mnemonic = "sub";  break;
                case Op::Mul:  mnemonic = "mul";  break;
                case Op::SDiv: mnemonic = "div";  break;
                case Op::UDiv: mnemonic = "divu"; break;
                case Op::SRem: mnemonic = "rem";  break;
                case Op::URem: mnemonic = "remu"; break;
                case Op::And:  mnemonic = "and";  break;
                case Op::Or:   mnemonic = "or";   break;
                case Op::Xor:  mnemonic = "xor";  break;
                case Op::Shl:  mnemonic = "sll";  break;
                case Op::AShr: mnemonic = "sra";  break;
                case Op::LShr: mnemonic = "srl";  break;
                default: break;
            }
            ra.loadOp(in.operands[0], "t0");
            ra.loadOp(in.operands[1], "t1");
            out.instr(mnemonic, "t0, t0, t1");
            ra.storeReg(in.result.text, "t0");
            break;
        }

        case Op::ICmp: {
            // 整数比较：rv32 只有 slt/sltu 两种真比较，其余谓词靠组合。
            // eq/ne 用 xor 归零再 seqz/snez；sgt/sle/sge 靠换位或加 seqz 取反。
            // 结果恒为 0/1，存进 4 字节溢出槽
            if (in.type.kind == ll::Type::Kind::I64) {
                std::cerr << "codegen: i64 icmp not supported yet (C4)\n";
                std::abort();
            }
            ra.loadOp(in.operands[0], "t0");
            ra.loadOp(in.operands[1], "t1");
            const std::string& p = in.auxStr;
            if      (p == "eq")  { out.instr("xor",  "t0, t0, t1"); out.instr("seqz", "t0, t0"); }
            else if (p == "ne")  { out.instr("xor",  "t0, t0, t1"); out.instr("snez", "t0, t0"); }
            else if (p == "slt") { out.instr("slt",  "t0, t0, t1"); }
            else if (p == "sgt") { out.instr("slt",  "t0, t1, t0"); }
            else if (p == "sle") { out.instr("slt",  "t0, t1, t0"); out.instr("seqz", "t0, t0"); }
            else if (p == "sge") { out.instr("slt",  "t0, t0, t1"); out.instr("seqz", "t0, t0"); }
            else if (p == "ult") { out.instr("sltu", "t0, t0, t1"); }
            else if (p == "ugt") { out.instr("sltu", "t0, t1, t0"); }
            else if (p == "ule") { out.instr("sltu", "t0, t1, t0"); out.instr("seqz", "t0, t0"); }
            else if (p == "uge") { out.instr("sltu", "t0, t0, t1"); out.instr("seqz", "t0, t0"); }
            else {
                std::cerr << "codegen: unknown icmp predicate: " << p << "\n";
                std::abort();
            }
            ra.storeReg(in.result.text, "t0");
            break;
        }

        case Op::ZExt:
            // 溢出槽统一 4 字节，小整数值高位本来就是 0——纯搬家
            ra.loadOp(in.operands[0], "t0");
            ra.storeReg(in.result.text, "t0");
            break;

        case Op::SExt:
            // C1 不会出现：IR 的 bool→i32 全走 zext，i32→i64 是 C4。
            // 真出现时按源宽度移位还原符号（i8：slli 24 + srai 24）
            std::cerr << "codegen: sext not supported yet\n";
            std::abort();

        case Op::Trunc: {
            // 掩码保留低位：目标 i1 → 0x1，i8 → 0xff（按 auxType.kind 区分，
            // 两者 size() 都是 1，不能靠大小判断）
            ra.loadOp(in.operands[0], "t0");
            int mask = (in.auxType.kind == ll::Type::Kind::I1) ? 0x1 : 0xff;
            out.instr("andi", "t0, t0, " + std::to_string(mask));
            ra.storeReg(in.result.text, "t0");
            break;
        }

        case Op::Br:
            // 无条件跳转到目标块标签
            out.instr("j", blockLabel(f.name, in.labels[0]));
            break;

        case Op::BrCond:
            // 条件（i1，值 0/1）非零跳 then，否则跳 else
            ra.loadOp(in.operands[0], "t0");
            out.instr("bnez", "t0, " + blockLabel(f.name, in.labels[0]));
            out.instr("j", blockLabel(f.name, in.labels[1]));
            break;

        case Op::Ret:
            // 返回值装 a0，现打 epilogue
            ra.loadOp(in.operands[0], "t0");
            out.instr("mv", "a0, t0");
            emitEpilogue(out, fi);
            break;

        case Op::RetVoid:
            // main 的返回已在 IR 阶段落成 ret i32 0，这里是 void 函数的路径
            emitEpilogue(out, fi);
            break;

        case Op::Call: {
            // 函数调用（ABI）：
            //   1. 前 8 个实参：求值 → 帧内暂存区 → 统一装进 a0-a7
            //   2. 第 9 个起的实参：求值后直接存到帧底外发区（不占寄存器），
            //      被调方从自己 frameSize+4k 处读
            //   3. call + 从 a0 收返回值
            // llvm.memcpy 内建特判为 libc 的 memcpy（丢弃第 4 个 i1 参数）
            std::string callee = in.args[0].second.text;
            if (!callee.empty() && callee[0] == '@') callee = callee.substr(1);
            int nArgs = (int)in.args.size() - 1;
            if (callee == "llvm.memcpy.p0.p0.i32") {
                callee = "memcpy";
                nArgs = 3;
            }
            int regArgs = std::min(nArgs, 8);
            for (int i = 1; i <= regArgs; ++i) {
                ra.loadOp(in.args[i].second, "t0");
                out.emitStore("t0", fi.callArgOff + 4 * (i - 1), "sp", 4);
            }
            for (int i = 0; i < regArgs; ++i) {
                out.emitLoad("a" + std::to_string(i), fi.callArgOff + 4 * i, "sp", 4);
            }
            // 压栈参数（第 9 个起）：放外发区，位置 = stackArgOff + 4*(参数序号-9)
            for (int i = 9; i <= nArgs; ++i) {
                ra.loadOp(in.args[i].second, "t0");
                out.emitStore("t0", fi.stackArgOff + 4 * (i - 9), "sp", 4);
            }
            out.instr("call", AsmPrinter::sanitize(callee));
            if (!in.result.text.empty()) {
                ra.storeReg(in.result.text, "a0");
            }
            break;
        }

        case Op::GEP:
            // 成员地址计算：auxType=容器（Array/Struct），operands=[基址,0,下标]，
            // 结果=基址+偏移，是地址值住溢出槽。Struct 偏移查布局表；
            // Array 常量下标编译期算偏移，变量下标运行时 mul
            int off = 0;
            if (in.auxType.kind == ll::Type::Kind::Struct) {
                int fieldIdx = in.operands[2].immValue();
                off = m.structLayouts.at(in.auxType.structName).fieldOffsets[fieldIdx];
            }

            //   B. Array（元素下标可能是 Imm 或 Reg）：
            //        int elemSize = llTypeSize(*in.auxType.elem, m);
            //      B1. 下标是 Imm：off = immValue() * elemSize → 常量偏移路径
            //      B2. 下标是 Reg：走"动态偏移"路径：
            //            ra.loadOp(in.operands[2], "t2");       // t2 = 下标值
            //            out.emitLoadImm("t0", elemSize);       // t0 = 元素大小
            //            out.instr("mul", "t2, t2, t0");        // t2 = 下标*大小
            //            （优化可选：elemSize 是 2 的幂时改用 slli）
            if (in.auxType.kind == ll::Type::Kind::Array) {
                int elemSize = llTypeSize(*in.auxType.elem, m);
                if (in.operands[2].isImm()) {
                    off = in.operands[2].immValue() * elemSize;
                } else {
                    // 变量下标：偏移 = 下标 × 元素大小，运行时算
                    ra.loadOp(in.operands[2], "t2");
                    out.emitLoadImm("t0", elemSize);
                    out.instr("mul", "t2, t2, t0");
                }
            }
            //
            // 第 2 步：基址 + 偏移 → 结果
            //   常量偏移：
            //     ra.loadOp(in.operands[0], "t1");               // t1 = 基址
            //     off == 0        → out.instr("mv", "t0, t1")
            //     off ∈ ±2047     → out.instr("addi", "t0, t1, off")
            //     否则 → out.emitLoadImm("t0", off); out.instr("add", "t0, t1, t0")
            //   动态偏移（t2 已是字节偏移）：
            //     ra.loadOp(in.operands[0], "t1");
            //     out.instr("add", "t0, t1, t2");
            //
            // 第 3 步：ra.storeReg(in.result.text, "t0")
            //
            // 注意：loadOp 只用 t0/t1/t6，动态路径里 t2 不会被 loadOp 覆盖，
            //       但 loadOp(基址, "t1") 必须放在 mul 之后（否则顺序无所谓，
            //       只要 t2 的生命周期不被打断）
            // 基址 + 偏移 → 结果（常量偏移走立即数路径，动态偏移已在 t2）
            ra.loadOp(in.operands[0], "t1");
            if (in.operands[2].isImm()) {
                if (off == 0) {
                    out.instr("mv", "t0, t1");
                } else if (off >= -2048 && off <= 2047) {
                    out.instr("addi", "t0, t1, " + std::to_string(off));
                } else {
                    out.emitLoadImm("t0", off);
                    out.instr("add", "t0, t1, t0");
                }
            } else {
                out.instr("add", "t0, t1, t2");
            }
            ra.storeReg(in.result.text, "t0");
            break;
    }
    (void)f; (void)m; (void)fi; (void)ra; (void)out;
}

// ---- 单函数翻译 ----
// 四步：layoutFrame 算帧 → globl/label 立入口 → prologue（开帧、存 ra、
// 参数 a0-a7 落溢出槽）→ 逐块贴块标签、逐条派给 emitInstr
void emitFunction(const ll::Function& f, const ll::Module& m, AsmPrinter& out) {
    FrameInfo fi = layoutFrame(f, m);
    RegAlloc ra(fi, out);

    out.globl(f.name);
    out.label(AsmPrinter::sanitize(f.name));
    // 开帧（frameSize 超立即数范围时降级 li+sub）
    if (fi.frameSize <= 2047) {
        out.instr("addi", "sp, sp, -" + std::to_string(fi.frameSize));
    } else {
        out.emitLoadImm("t0", fi.frameSize);
        out.instr("sub", "sp, sp, t0");
    }
    out.emitStore("ra", fi.raOffset, "sp", 4);
    // 参数落槽：a0-a7 → 各参数的溢出槽；
    // 第 9 个起的参数由调用方压在栈上（我们的帧顶 frameSize+4k 处），读回落槽
    // （注意键要带 '%' 前缀，与操作数里的 Reg 文本一致）
    for (int i = 0; i < (int)f.params.size() && i < 8; ++i) {
        out.emitStore("a" + std::to_string(i), fi.spillOff.at("%" + f.params[i].second), "sp", 4);
    }
    for (int i = 8; i < (int)f.params.size(); ++i) {
        out.emitLoad("t0", fi.frameSize + 4 * (i - 8), "sp", 4);
        out.emitStore("t0", fi.spillOff.at("%" + f.params[i].second), "sp", 4);
    }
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

    // 字符串常量铺 .rodata 段（有字面量才开段）：
    // 标签名 sanitize 后与 loadOp 的 Global 分支一致，asciz 补 \0
    if (!m.globals.empty()) {
        out.section(".rodata");
        for (const auto& [name, content] : m.globals) {
            out.label(AsmPrinter::sanitize(name));
            out.asciz(content);
        }
    }
    out.section(".text");
    for (const ll::Function& f : m.functions) emitFunction(f, m, out);
    return out.str();
}

} // namespace codegen
