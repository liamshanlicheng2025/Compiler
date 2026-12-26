#include "codegen/frame.h"

#include <algorithm>
#include <cstdio>
#include <vector>

// ============================================================
// frame：栈帧布局的实现（规则见 docs/ir-to-asm-rules.md §2）
// ============================================================

namespace codegen {

// 按 IR type 求 alloca 槽的 (大小, 对齐)；Struct 查模块布局表
static std::pair<int, int> slotSizeAlign(const ll::Type& t, const ll::Module& m) {
    switch (t.kind) {
        case ll::Type::Kind::I1:
        case ll::Type::Kind::I8:
            return {1, 1};
        case ll::Type::Kind::I32:
        case ll::Type::Kind::Ptr:
        case ll::Type::Kind::F32:
            return {4, 4};
        case ll::Type::Kind::I64:
        case ll::Type::Kind::F64:
            return {8, 8};
        case ll::Type::Kind::Array: {
            auto [es, ea] = slotSizeAlign(*t.elem, m);
            return {es * t.arrayLen, ea};
        }
        case ll::Type::Kind::Struct: {
            const ll::StructLayout& l = m.structLayouts.at(t.structName);
            return {l.bytes, l.align};
        }
        default:
            return {0, 1};
    }
}

FrameInfo layoutFrame(const ll::Function& f, const ll::Module& m) {
    struct SlotReq {
        std::string name;
        int size;
        int align;
    };
    std::vector<SlotReq> allocas;
    std::vector<SlotReq> spills;
    bool hasCall = false;
    int maxCallArgs = 0;
    for (const ll::BasicBlock& bb : f.blocks) {
        for (const ll::Instr& in : bb.instrs) {
            if (in.op == ll::OpCode::Alloca) {
                auto [sz, al] = slotSizeAlign(in.type, m);
                allocas.push_back({in.result.text, sz, al});
            } else if (!in.result.text.empty()) {
                // 溢出槽最小 4 字节（storeReg 一律 sw，小槽会被踩邻居）；
                // i64 结果 8 字节（C4）。结果类型按指令种类取：
                // ICmp→i1、ZExt/SExt/Trunc→auxType、其余→type
                ll::Type rt = in.type;
                if (in.op == ll::OpCode::ICmp) rt = ll::Type::i1();
                else if (in.op == ll::OpCode::ZExt || in.op == ll::OpCode::SExt ||
                         in.op == ll::OpCode::Trunc) rt = in.auxType;
                bool wide = (rt.kind == ll::Type::Kind::I64);
                spills.push_back({in.result.text, wide ? 8 : 4, wide ? 8 : 4});
            }
            if (in.op == ll::OpCode::Call) {
                hasCall = true;
                maxCallArgs = std::max(maxCallArgs, (int)in.args.size() - 1);
            }
        }
    }

    // 第二遍：排偏移。顺序 ra 槽 → 调用参数暂存区 → alloca 区（对齐降序）
    // → 溢出槽区（含参数），收尾 16 对齐
    auto alignUp = [](int off, int a) {
        return (off + a - 1) / a * a;
    };
    FrameInfo fi;
    int off = 0;
    // 外发压栈参数区：放在帧底（offset 0），被调方从自己 frameSize+4k 读
    fi.stackArgOff = off;
    off += 4 * std::max(0, maxCallArgs - 8);
    // ra 槽：统一保留（叶子函数优化省 4 字节不值得引入两套 prologue 约定）
    off = alignUp(off, 4);
    fi.raOffset = off;
    off += 4;
    fi.callArgOff = off;
    off += std::min(maxCallArgs, 8) * 4;
    std::sort(allocas.begin(), allocas.end(), [](auto& a, auto& b) {
       return a.align > b.align;
    });
    for (auto& s : allocas) {
        off = alignUp(off, s.align);
        fi.allocaOff[s.name] = off;
        off += s.size;
    }
    for (auto& [ty, name] : f.params) {
        // params 里存的名字不带 '%'（打印时才加），操作数里的 Reg 文本带 '%'
        // ——统一成带 '%' 的再登记，保证 loadOp 能查到
        (void)ty;
        spills.push_back({"%" + name, 4, 4});
    }
    for (auto& s : spills) {
        if (fi.spillOff.count(s.name)) continue;
        off = alignUp(off, s.align);
        fi.spillOff[s.name] = off;
        off += s.size;
    }
    fi.frameSize = alignUp(off, 16);
    if (fi.frameSize > 28 * 1024) fprintf(stderr, "warning: frame %d bytes\n", fi.frameSize);
    return fi;
}

} // namespace codegen
