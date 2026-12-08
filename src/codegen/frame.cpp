#include "codegen/frame.h"

// ============================================================
// layoutFrame 伪代码（两遍扫描 + 一次收尾）：
//
// 槽大小/对齐规则（rv32 ilp32，与 IR 阶段 sizeOfType 同规则）：
//   i1/i8 → 1 字节，对齐 1；i32/ptr → 4 对齐 4；i64 → 8 对齐 8；
//   Array → type.size()，对齐 = 元素对齐（简化：直接按 4，元素含 i64 才 8）；
//   Struct → m.structLayouts.at(structName).bytes / .align。
//   ★ 简化许可：标量 alloca 槽统一按 4 对齐占位（i8 槽也占 4 字节）——
//     load/store 宽度由指令 type 决定，槽位大一号不影响正确性，
//     只浪费 3 字节。数组/struct 的 alloca 必须按真实 size，
//     因为 GEP 按元素真实偏移寻址。
//
// 第一遍——收集槽位需求：
//   for (instr in 所有 block)：
//     Alloca：result.text → 记 (大小, 对齐)。★不要再为它建溢出槽。
//     其它有 result（result.text 非空）的指令：
//       i64 结果 → 溢出槽 8 字节对齐 8（C4 才出现，先登记规则）；
//       其余 → 溢出槽 4 字节对齐 4。
//   函数参数 f.params：每个参数名一个 4 字节溢出槽
//     （prologue 把 a0-a7 存进来；sret 的隐藏 ptr 参数同规则）。
//
// 第二遍——排偏移（offset 从 0 累加，每放一个槽先 offset = align_up(offset, 槽对齐)）：
//   1. ra 槽：4 字节，记 raOffset；
//   2. 参数暂存区：32 字节（8 槽 × 4），记 callArgOff——call 翻译时先把
//      实参值逐个存这里，避免装载过程互相覆盖 a 寄存器；
//   3. alloca 槽区：按"对齐大的先放"排序后排，减少填充浪费；
//      每个 alloca 结果名 → allocaOff；
//   4. 溢出槽区：每个寄存器名 → spillOff。
//
// 收尾：
//   frameSize = align_up(offset, 16)。
//   ★ REIMU 栈只有 32KB：frameSize 超过 ~28KB 时打印一行 warning 到 stderr
//     （不报错，先跑；大帧测试点 RE 时再来做槽位复用——计划文档 §6 风险 1）。
// ============================================================

namespace codegen {

FrameInfo layoutFrame(const ll::Function& f, const ll::Module& m) {
    // TODO(C1)：按上面伪代码实现
    (void)f; (void)m;
    return {};
}

} // namespace codegen
