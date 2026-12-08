#include "codegen/regalloc.h"

// ============================================================
// loadOp(v, tmp) 伪代码——按 Value 三态分派：
//
//   Imm：    out_.emitLoadImm(tmp, v.immValue())
//            （超 12 位常量自动 lui+addi，AsmPrinter 已处理）
//
//   Reg：    先查 frame_.allocaOff：
//              命中 → loadAllocaAddr(v.text, tmp) 直接返回
//              （alloca 的"值"是槽地址本身，槽里没有指针可读）
//            否则查 frame_.spillOff：
//              命中 → out_.emitLoad(tmp, 偏移, "sp", 4)
//              都没中 → 编译器内部 bug，往 stderr 打印寄存器名并 abort
//                       （早暴露比生成错误汇编好）
//
//   Global： TODO(C2)——目前只有字符串常量 @.str.N（text 带 '@' 前缀）。
//            取地址：把名字 sanitize 后 lui tmp, %hi(label) + addi tmp, tmp, %lo(label)。
//            ★ REIMU 不认 %hi/%lo 重定位的话，备选方案：
//              把 .rodata 放固定地址，直接在汇编期算绝对地址。
//            （call 的 callee 也是 Global，但 callee 不走 loadOp——
//             它翻译成 call 指令的操作数，在 codegen.cpp 的 Call 分支处理）
//
// storeReg(regName, tmp) 伪代码：
//   查 frame_.spillOff.at(regName) → out_.emitStore(tmp, 偏移, "sp", 4)
//   （alloca 结果名永远不会出现在这里：Alloca 分支不产生指令）
//
// loadAllocaAddr(regName, tmp) 伪代码：
//   off = frame_.allocaOff.at(regName)；
//   off ∈ [-2048,2047] → addi tmp, sp, off
//   否则 → emitLoadImm(tmp, off) + add tmp, sp, tmp
// ============================================================

namespace codegen {

void RegAlloc::loadOp(const ll::Value& v, const std::string& tmp) {
    // TODO(C1)：按上面伪代码实现（Global 分支留 C2，先 abort 占位）
    (void)v; (void)tmp;
}

void RegAlloc::storeReg(const std::string& regName, const std::string& tmp) {
    // TODO(C1)：按上面伪代码实现
    (void)regName; (void)tmp;
}

void RegAlloc::loadAllocaAddr(const std::string& regName, const std::string& tmp) {
    // TODO(C1)：按上面伪代码实现
    (void)regName; (void)tmp;
}

} // namespace codegen
