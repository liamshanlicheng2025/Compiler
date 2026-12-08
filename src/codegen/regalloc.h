#pragma once

// ============================================================
// regalloc：寄存器分配 v1 —— 朴素全溢出（计划文档 §4）
//
// 策略：所有虚拟寄存器住栈槽，物理寄存器只用 t0-t2 做装卸
// （t6 保留给 AsmPrinter 内部）。每条 IR 指令的翻译模式固定：
//   loadOp(左操作数, t0); loadOp(右操作数, t1);
//   <一条 rv32 指令>; storeReg(结果, t0);
// 慢，但绝对正确；v2 线性扫描留给 Optimize 阶段替换本文件。
// ============================================================

#include <string>

#include "codegen/asm_printer.h"
#include "codegen/frame.h"
#include "ir/ll.h"

namespace codegen {

class RegAlloc {
public:
    RegAlloc(const FrameInfo& frame, AsmPrinter& out) : frame_(frame), out_(out) {}

    // 把操作数 v 的值装进物理寄存器 tmp
    void loadOp(const ll::Value& v, const std::string& tmp);

    // 把物理寄存器 tmp 的值写回虚拟寄存器 regName（"%5"/"%a"）的溢出槽
    void storeReg(const std::string& regName, const std::string& tmp);

    // alloca 结果当地址用：addi tmp, sp, allocaOff（大帧自动降级 li+add）
    void loadAllocaAddr(const std::string& regName, const std::string& tmp);

private:
    const FrameInfo& frame_;
    AsmPrinter& out_;
};

} // namespace codegen
