#include "codegen/regalloc.h"

#include <cstdlib>
#include <iostream>

// ============================================================
// regalloc v1：朴素全溢出（规则见 docs/ir-to-asm-rules.md §5）
// ============================================================

namespace codegen {

// 按 Value 三态分派装载：Imm→立即数；Reg→先查 allocaOff（命中=槽地址本身，
// addi 现算）再查 spillOff（命中=槽里存的数据，lw 读回）；
// Global（字符串常量取地址）是 C2 的活，先 abort 占位
void RegAlloc::loadOp(const ll::Value& v, const std::string& tmp) {
    if (v.kind == ll::Value::Kind::Imm) {
        out_.emitLoadImm(tmp, v.immValue());
        return;
    }
    if (v.kind == ll::Value::Kind::Global) {
        // TODO(C2) 字符串常量取地址。伪代码：
        //   // text 带 '@'（"@.str.0"），sanitize 后与 .rodata 段标签一致
        //   std::string label = AsmPrinter::sanitize(v.text);
        //   // %hi/%lo 是汇编器/链接器重定位：lui 装符号地址高 20 位，
        //   // addi 补低 12 位（REIMU 已验证支持——runtime.s 里 clang
        //   // 生成的字符串寻址就是这么写的）
        //   out_.instr("lui",  tmp + ", %hi(" + label + ")");
        //   out_.instr("addi", tmp + ", " + tmp + ", %lo(" + label + ")");
        //   return;
        std::string label = AsmPrinter::sanitize(v.text);
        out_.instr("lui", tmp + ", %hi(" + label + ")");
        out_.instr("addi", tmp + ", " + tmp + ", %lo(" + label + ")");
        return;
    }
    // Reg：两张表各查一次
    if (frame_.allocaOff.count(v.text)) {
        loadAllocaAddr(v.text, tmp);
        return;
    }
    auto it = frame_.spillOff.find(v.text);
    if (it != frame_.spillOff.end()) {
        out_.emitLoad(tmp, it->second, "sp", 4);
        return;
    }
    std::cerr << "regalloc: unknown register: " << v.text << std::endl;
    std::abort();
}

// 把 tmp 写回虚拟寄存器的溢出槽；查不到=编译器内部 bug，立即 abort
void RegAlloc::storeReg(const std::string& regName, const std::string& tmp) {
    auto it = frame_.spillOff.find(regName);
    if (it == frame_.spillOff.end()) {
        std::cerr << "regalloc: storeReg to unknown register: "
                  << regName << std::endl;
        std::abort();
    }
    out_.emitStore(tmp, it->second, "sp", 4);
}

// alloca 结果当地址用：addi 现算；偏移超 12 位立即数范围时
// 先 emitLoadImm 把偏移装进 tmp，再走寄存器加法
void RegAlloc::loadAllocaAddr(const std::string& regName, const std::string& tmp) {
    int off = frame_.allocaOff.at(regName);
    if (off >= -2048 && off <= 2047) {
        out_.instr("addi", tmp + ", sp, " + std::to_string(off));
    } else {
        out_.emitLoadImm(tmp, off);
        out_.instr("add", tmp + ", sp, " + tmp);
    }
}

} // namespace codegen
