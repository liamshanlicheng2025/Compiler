#pragma once

// ============================================================
// codegen：ll::Module 对象树 → rv32im 汇编文本（编译器第 5 阶段）
//
// 入口只有一个：emitAsm(const ll::Module&)。IR 阶段通过
// IRGenerator::module() 交付完整对象树（含 structLayouts 布局表），
// 本阶段全程不解析任何文本。
//
// 文件划分（docs/codegen-overview-and-plan.md §4）：
//   codegen.*      入口：遍历 Module/Function/BasicBlock，驱动指令选择
//   frame.*        栈帧布局：alloca + 溢出槽偏移表（C1）
//   regalloc.*     寄存器分配：v1 朴素全溢出（C1），v2 线性扫描（优化阶段）
//   asm_printer.*  RISC-V 行打印，唯一懂 REIMU 伪指令白名单的地方（C1）
// ============================================================

#include <string>

#include "ir/ll.h"

namespace codegen {

// 输出 REIMU 白名单兼容的 rv32im 汇编文本
std::string emitAsm(const ll::Module& m);

} // namespace codegen
