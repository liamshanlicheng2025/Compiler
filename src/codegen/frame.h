#pragma once

// ============================================================
// frame：栈帧布局（计划文档 §4/§6）
//
// 一个函数的帧长这样（偏移一律相对开帧后的 sp）：
//
//   高地址 ┌─────────────────────┐
//         │ ra 保存槽            │ ← 非叶子函数必须保存返回地址
//         ├─────────────────────┤
//         │ 调用参数暂存区 32B    │ ← call 前先把实参值摆这里，再统一装进 a0-a7
//         ├─────────────────────┤
//         │ alloca 槽区          │ ← %x.addr 等，大小按 IR type
//         ├─────────────────────┤
//         │ 溢出槽区             │ ← 每个有结果的虚拟寄存器一个槽
//   低地址 └─────────────────────┘ ← sp
//
// 注意：alloca 的"值"= 槽的地址本身，不给它开溢出槽；
// 用到 alloca 结果当指针时直接 addi t, sp, off 现算（见 regalloc）。
// ============================================================

#include <string>
#include <unordered_map>

#include "ir/ll.h"

namespace codegen {

struct FrameInfo {
    int frameSize = 0;      // 总帧大小（向上取整到 16，psABI 栈对齐要求）
    int raOffset = 0;       // ra 保存槽偏移
    int callArgOff = 0;     // 调用参数暂存区起点（32 字节，8 个槽）
    int stackArgOff = 0;    // 外发压栈参数区起点（帧底，4*maxStackArgs 字节；
                            // 第 9 个起的实参放这里，被调方从 frameSize+4k 读）
    // alloca 结果寄存器名（%x.addr）→ 槽偏移。
    // 查到了说明这个寄存器的"值"是地址本身：用 addi 现算，不做 lw。
    std::unordered_map<std::string, int> allocaOff;
    // 其余虚拟寄存器（编号 %0.. 与函数参数名）→ 溢出槽偏移
    std::unordered_map<std::string, int> spillOff;
};

// 扫描函数体，排出整个帧。Struct/Array 的大小查 m.structLayouts / type.size()
FrameInfo layoutFrame(const ll::Function& f, const ll::Module& m);

} // namespace codegen
