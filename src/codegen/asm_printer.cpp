#include "codegen/asm_printer.h"

namespace codegen {

void AsmPrinter::section(const std::string& name) {
    out_ << ".section " << name << "\n";
}

void AsmPrinter::globl(const std::string& name) {
    out_ << ".globl " << sanitize(name) << "\n";
}

void AsmPrinter::label(const std::string& name) {
    out_ << name << ":\n";
}

void AsmPrinter::instr(const std::string& op, const std::string& ops) {
    out_ << "    " << op;
    if (!ops.empty()) out_ << " " << ops;
    out_ << "\n";
}

void AsmPrinter::comment(const std::string& text) {
    out_ << "    # " << text << "\n";
}

void AsmPrinter::asciz(const std::string& raw) {
    // 不可打印字符/引号/反斜杠转义为八进制 \ooo（GNU as 语法）。
    // 若 REIMU 的 .asciz 不认转义，备选方案：逐字节 .byte v1, v2, ..., 0
    out_ << "    .asciz \"";
    char buf[8];
    for (unsigned char c : raw) {
        if (c >= 32 && c <= 126 && c != '"' && c != '\\') {
            out_ << static_cast<char>(c);
        } else {
            std::snprintf(buf, sizeof buf, "\\%03o", c);
            out_ << buf;
        }
    }
    out_ << "\"\n";
}

void AsmPrinter::emitLoadImm(const std::string& reg, long long v) {
    if (v >= -2048 && v <= 2047) {
        instr("li", reg + ", " + std::to_string(v));
        return;
    }
    // lui 取高 20 位；低 12 位作为有符号数由 addi 补，先把进位并进高位：
    //   hi = (v + 0x800) >> 12   （低 12 位 >= 0x800 时向高位进 1）
    long long hi = (v + 0x800) >> 12;
    long long lo = v - (hi << 12);              // lo ∈ [-2048, 2047]
    instr("lui", reg + ", " + std::to_string(hi & 0xFFFFF));
    instr("addi", reg + ", " + reg + ", " + std::to_string(lo));
}

void AsmPrinter::emitLoad(const std::string& dst, long long off,
                          const std::string& base, int sizeBytes,
                          const std::string& tmp) {
    const char* m = (sizeBytes == 1) ? "lbu" : "lw";
    if (off >= -2048 && off <= 2047) {
        instr(m, dst + ", " + std::to_string(off) + "(" + base + ")");
        return;
    }
    emitLoadImm(tmp, off);
    instr("add", tmp + ", " + base + ", " + tmp);
    instr(m, dst + ", 0(" + tmp + ")");
}

void AsmPrinter::emitStore(const std::string& src, long long off,
                           const std::string& base, int sizeBytes,
                           const std::string& tmp) {
    const char* m = (sizeBytes == 1) ? "sb" : "sw";
    if (off >= -2048 && off <= 2047) {
        instr(m, src + ", " + std::to_string(off) + "(" + base + ")");
        return;
    }
    emitLoadImm(tmp, off);
    instr("add", tmp + ", " + base + ", " + tmp);
    instr(m, src + ", 0(" + tmp + ")");
}

std::string AsmPrinter::sanitize(const std::string& name) {
    std::string s;
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_';
        s += ok ? c : '_';
    }
    return s;
}

} // namespace codegen
