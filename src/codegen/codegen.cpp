#include "codegen/codegen.h"

#include <sstream>

// ============================================================
// C0 状态：管线直通（骨架）。遍历对象树、输出注释头，不产生指令。
// C1 起在这里做指令选择：OpCode 全集 24 种（见 ll.h），
// 约束：REIMU 伪指令白名单、rv32im、ilp32、栈 32KB（见计划文档 §3/§6）。
// ============================================================

namespace codegen {

std::string emitAsm(const ll::Module& m) {
    std::ostringstream out;
    out << "# Rx compiler: rv32im assembly (REIMU)\n";
    out << "# module: " << m.functions.size() << " functions, "
        << m.globals.size() << " string constants, "
        << m.structLayouts.size() << " struct layouts\n";
    // TODO(C1): 遍历 m.functions，逐 BasicBlock 做指令选择；
    //           字符串常量（m.globals）放 .section .rodata（.asciz），
    //           取地址用 lui+addi（REIMU 不认 la 伪指令）
    return out.str();
}

} // namespace codegen
