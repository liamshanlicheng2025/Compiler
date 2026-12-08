#pragma once

// ============================================================
// AsmPrinter：RISC-V 汇编行打印。
// 全项目唯一懂 REIMU 伪指令白名单的地方（计划文档 §3）：
//   只用 .section/.align/.byte/.word/.asciz/.zero/.globl，
//   禁止 .comm/.cfi_*/.file；la 不认，取地址一律 lui+addi。
// 另外两个统一在此处理的规范坑：
//   1. 立即数/偏移超 12 位（addi/lw/sw 立即数范围 [-2048, 2047]）
//      → emitLoadImm 自动落回 lui+addi；
//   2. 标签字符消毒：IR 标签含 '.'（if.then.1），汇编标签统一
//      只留 [A-Za-z0-9_]。
// 约定：t6 保留给本类内部做大偏移临时寄存器，codegen 的数据
//       临时只用 t0-t2。
// ============================================================

#include <sstream>
#include <string>

namespace codegen {

class AsmPrinter {
public:
    void section(const std::string& name);   // .section .text / .rodata
    void globl(const std::string& name);     // .globl main
    void label(const std::string& name);     // "name:"
    void instr(const std::string& op, const std::string& ops = "");
    void comment(const std::string& text);   // "# ..."
    void asciz(const std::string& raw);      // .asciz "..."（转义不可打印字符）

    // 立即数装载：v ∈ [-2048,2047] → li reg, v；
    // 否则 lui reg, hi20 + addi reg, reg, lo12（处理低 12 位符号进位）
    void emitLoadImm(const std::string& reg, long long v);

    // 带偏移访存。off ∈ [-2048,2047]：直接 lw reg, off(base)；
    // 超出范围：先 emitLoadImm(tmp, off) + add tmp, base, tmp，再 0(tmp)。
    // sizeBytes: 1 → lbu/sb，4 → lw/sw（8 字节的 i64 在 C4 拆两条，不走这里）。
    // tmp 是大偏移时用的临时寄存器，不得与 dst/src/base 相同。
    void emitLoad(const std::string& dst, long long off, const std::string& base,
                  int sizeBytes, const std::string& tmp = "t6");
    void emitStore(const std::string& src, long long off, const std::string& base,
                   int sizeBytes, const std::string& tmp = "t6");

    // 标签字符消毒：只留 [A-Za-z0-9_]，其余替换为 '_'
    static std::string sanitize(const std::string& name);

    std::string str() const { return out_.str(); }

private:
    std::ostringstream out_;
};

} // namespace codegen
