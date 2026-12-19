/// x86-64 memory access emission: array-indexed deref/store, offset-based
/// deref/store (struct fields), address-of computations.
///
/// @file PlnX86Mem.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnX86CodeGen.h"
#include "PlnX86Internal.h"
#include <iostream>
#include <cstdlib>

using namespace std;

// The memory operand of base + idx*scale + offset. SIB scales stop at 8, so a
// wider stride (a flo80's 16) is computed into %r11 first.
static string indexedAddr(ostream& out, const string& base_reg, const string& idx_reg, int scale, int offset)
{
    string disp = offset ? std::to_string(offset) : "";
    if (scale == 1 || scale == 2 || scale == 4 || scale == 8)
        return disp + "(" + base_reg + ", " + idx_reg + ", " + std::to_string(scale) + ")";
    out << "\timulq $" << scale << ", " << idx_reg << ", %r11\n";
    out << "\taddq " << base_reg << ", %r11\n";
    return disp + "(%r11)";
}

// The index's register, or %r11 loaded from its stack slot.
static string idxReg(ostream& out, const PhysLoc& loc, const X86Frame& frame)
{
    if (!loc.isStack()) return x86RegName(loc.reg);
    if (loc.type == VRegType::Uint32)
        out << "\tmovl " << frame.slot(loc.stackOffset) << ", %r11d\n";
    else
        out << "\tmovq " << frame.slot(loc.stackOffset) << ", %r11\n";
    return "%r11";
}

void PlnX86CodeGen::emitInstrDerefLoadIdx(const DerefLoadIdx& dl, const RegMap& rm)
{
    if (!rm.count(dl.dst) || !rm.count(dl.base) || !rm.count(dl.idx)) return;
    if (rm.at(dl.dst).inPlace()) return;  // its reader loads it
    const PhysLoc& base_loc = rm.at(dl.base);
    const PhysLoc& idx_loc  = rm.at(dl.idx);
    const PhysLoc& dst_loc  = rm.at(dl.dst);
    const char*    mov      = movInstrForType(dl.type);

    string base_reg;
    if (!base_loc.isStack()) {
        base_reg = x86RegName(base_loc.reg);
    } else {
        out << "\tmovq " << frame.slot(base_loc.stackOffset) << ", %r10\n";
        base_reg = "%r10";
    }

    string addr = indexedAddr(out, base_reg, idxReg(out, idx_loc, frame), dl.scale, dl.offset);
    if (!dst_loc.isStack()) {
        out << "\t" << mov << " " << addr << ", "
            << sizedRegName(dst_loc.reg, dl.type) << "\n";
    } else {
        string scratch = movedViaXmm(dl.type) ? "%xmm8" : sizedRegName("%rax", dl.type);
        out << "\t" << mov << " " << addr << ", " << scratch << "\n";
        out << "\t" << mov << " " << scratch << ", "
            << frame.slot(dst_loc.stackOffset) << "\n";
    }
}

void PlnX86CodeGen::emitInstrDerefStoreIdx(const DerefStoreIdx& ds, const RegMap& rm)
{
    if (!rm.count(ds.base) || !rm.count(ds.idx) || !rm.count(ds.src)) return;
    const PhysLoc& base_loc = rm.at(ds.base);
    const PhysLoc& idx_loc  = rm.at(ds.idx);
    const PhysLoc& src_loc  = rm.at(ds.src);
    const char*    mov      = movInstrForType(ds.type);

    string base_reg;
    if (!base_loc.isStack()) {
        base_reg = x86RegName(base_loc.reg);
    } else {
        out << "\tmovq " << frame.slot(base_loc.stackOffset) << ", %r10\n";
        base_reg = "%r10";
    }

    string addr = indexedAddr(out, base_reg, idxReg(out, idx_loc, frame), ds.scale, ds.offset);
    if (!src_loc.isStack() || src_loc.isImm) {
        string src = src_loc.isImm ? srcOperand(src_loc) : sizedRegName(src_loc.reg, ds.type);
        out << "\t" << mov << " " << src << ", " << addr << "\n";
    } else {
        string scratch = movedViaXmm(ds.type) ? "%xmm8" : sizedRegName("%rax", ds.type);
        out << "\t" << mov << " " << srcOperand(src_loc) << ", " << scratch << "\n";
        out << "\t" << mov << " " << scratch << ", " << addr << "\n";
    }
}

void PlnX86CodeGen::emitInstrDerefUpdate(const DerefUpdate& du, const RegMap& rm)
{
    static const char* names[] = { "add", "sub", "and", "or", "xor" };
    const PhysLoc& src_loc = rm.at(du.src);
    string src;
    if (src_loc.isImm) {
        src = srcOperand(src_loc);
    } else if (!src_loc.isStack()) {
        src = sizedRegName(src_loc.reg, du.type);
    } else {
        src = sizedRegName("%rax", du.type);
        out << "\t" << movInstrForType(du.type) << " " << srcOperand(src_loc) << ", " << src << "\n";
    }
    string addr;
    if (du.idx < 0) {
        addr = derefAddr(rm.at(du.ptr), du.offset);
    } else {
        const PhysLoc& base_loc = rm.at(du.ptr);
        string base_reg;
        if (!base_loc.isStack()) {
            base_reg = x86RegName(base_loc.reg);
        } else {
            out << "\tmovq " << frame.slot(base_loc.stackOffset) << ", %r10\n";
            base_reg = "%r10";
        }
        addr = indexedAddr(out, base_reg, idxReg(out, rm.at(du.idx), frame), du.scale, du.offset);
    }
    out << "\t" << names[(int)du.op] << widthSuffix(intWidth(du.type)) << " " << src << ", " << addr << "\n";
}

void PlnX86CodeGen::emitInstrCalcAddrIdx(const CalcAddrIdx& ca, const RegMap& rm)
{
    if (!rm.count(ca.dst) || !rm.count(ca.base) || !rm.count(ca.idx)) return;
    const PhysLoc& base_loc = rm.at(ca.base);
    const PhysLoc& idx_loc  = rm.at(ca.idx);
    const PhysLoc& dst_loc  = rm.at(ca.dst);

    string base_reg;
    if (!base_loc.isStack()) {
        base_reg = x86RegName(base_loc.reg);
    } else {
        out << "\tmovq " << frame.slot(base_loc.stackOffset) << ", %r10\n";
        base_reg = "%r10";
    }

    string addr = indexedAddr(out, base_reg, idxReg(out, idx_loc, frame), ca.scale, ca.offset);
    if (!dst_loc.isStack()) {
        out << "\tleaq " << addr << ", " << x86RegName(dst_loc.reg) << "\n";
    } else {
        out << "\tleaq " << addr << ", %r11\n";
        out << "\tmovq %r11, " << frame.slot(dst_loc.stackOffset) << "\n";
    }
}

void PlnX86CodeGen::emitInstrDerefLoad(const DerefLoad& dl, const RegMap& rm)
{
    if (!rm.count(dl.dst) || !rm.count(dl.ptr)) return;
    if (rm.at(dl.dst).inPlace()) return;  // its reader loads it
    const PhysLoc& ptr_loc = rm.at(dl.ptr);
    const PhysLoc& dst_loc = rm.at(dl.dst);
    const char* mov = movInstrForType(dl.type);

    string addr = derefAddr(ptr_loc, dl.offset);

    if (!dst_loc.isStack()) {
        out << "\t" << mov << " " << addr << ", "
            << sizedRegName(dst_loc.reg, dl.type) << "\n";
    } else {
        string scratch = movedViaXmm(dl.type) ? "%xmm8" : sizedRegName("%rax", dl.type);
        out << "\t" << mov << " " << addr << ", " << scratch << "\n";
        out << "\t" << mov << " " << scratch << ", "
            << frame.slot(dst_loc.stackOffset) << "\n";
    }
}

void PlnX86CodeGen::emitInstrCalcAddr(const CalcAddr& ca, const RegMap& rm)
{
    if (!rm.count(ca.dst) || !rm.count(ca.ptr)) return;
    const PhysLoc& ptr_loc = rm.at(ca.ptr);
    const PhysLoc& dst_loc = rm.at(ca.dst);

    string addr = derefAddr(ptr_loc, ca.offset);

    if (!dst_loc.isStack()) {
        out << "\tleaq " << addr << ", " << x86RegName(dst_loc.reg) << "\n";
    } else {
        out << "\tleaq " << addr << ", %r11\n";
        out << "\tmovq %r11, " << frame.slot(dst_loc.stackOffset) << "\n";
    }
}

void PlnX86CodeGen::emitInstrLeaLocal(const LeaLocal& ll, const RegMap& rm)
{
    if (!rm.count(ll.dst) || !rm.count(ll.local)) return;
    const PhysLoc& local_loc = rm.at(ll.local);
    const PhysLoc& dst_loc   = rm.at(ll.dst);

    if (!local_loc.isStack()) {
        // RegAlloc must force every address-taken local to a stack slot (isVar).
        std::cerr << "PlnX86CodeGen: address-taken local is not on the stack\n";
        std::abort();
    }

    string addr = frame.slot(local_loc.stackOffset);
    if (!dst_loc.isStack()) {
        out << "\tleaq " << addr << ", " << x86RegName(dst_loc.reg) << "\n";
    } else {
        out << "\tleaq " << addr << ", %r11\n";
        out << "\tmovq %r11, " << frame.slot(dst_loc.stackOffset) << "\n";
    }
}

// The memory `offset` bytes past where `ptr` points; a pointer on the stack is
// loaded into %r10 first.
string PlnX86CodeGen::derefAddr(const PhysLoc& ptr, int offset)
{
    if (ptr.frameBlock >= 0) return frame.slot(blockOffsets.at(ptr.frameBlock) + offset);
    string ptr_reg;
    if (!ptr.isStack()) {
        ptr_reg = x86RegName(ptr.reg);
    } else {
        out << "\tmovq " << frame.slot(ptr.stackOffset) << ", %r10\n";
        ptr_reg = "%r10";
    }
    return (offset ? std::to_string(offset) : "") + "(" + ptr_reg + ")";
}

void PlnX86CodeGen::emitInstrFrameAddr(const FrameAddr& fa, const RegMap& rm)
{
    if (!rm.count(fa.dst)) return;
    const PhysLoc& dst_loc = rm.at(fa.dst);
    if (dst_loc.inPlace()) return;  // its readers name the frame
    string addr = frame.slot(blockOffsets.at(fa.block));
    if (!dst_loc.isStack()) {
        out << "\tleaq " << addr << ", " << x86RegName(dst_loc.reg) << "\n";
    } else {
        out << "\tleaq " << addr << ", %r11\n";
        out << "\tmovq %r11, " << frame.slot(dst_loc.stackOffset) << "\n";
    }
}

void PlnX86CodeGen::emitInstrDerefStore(const DerefStore& ds, const RegMap& rm)
{
    if (!rm.count(ds.ptr) || !rm.count(ds.src)) return;
    const PhysLoc& ptr_loc = rm.at(ds.ptr);
    const PhysLoc& src_loc = rm.at(ds.src);
    const char* mov = movInstrForType(ds.type);

    string addr = derefAddr(ptr_loc, ds.offset);

    if (!src_loc.isStack() || src_loc.isImm) {
        string src = src_loc.isImm ? srcOperand(src_loc) : sizedRegName(src_loc.reg, ds.type);
        out << "\t" << mov << " " << src << ", " << addr << "\n";
    } else {
        string scratch = movedViaXmm(ds.type) ? "%xmm8" : sizedRegName("%rax", ds.type);
        out << "\t" << mov << " " << srcOperand(src_loc) << ", " << scratch << "\n";
        out << "\t" << mov << " " << scratch << ", " << addr << "\n";
    }
}
