/// x86-64 arithmetic, comparison, and type-conversion emission.
///
/// @file PlnX86Arith.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnX86CodeGen.h"
#include "PlnX86Internal.h"
#include <iostream>
#include <cstdlib>

using namespace std;

void PlnX86CodeGen::emitBinArith(const string& op, VReg dst, VReg lhs, VReg rhs, VRegType type, const RegMap& rm)
{
    if (type == VRegType::Vec128) {
        emitPackLogic(op, dst, lhs, rhs, rm);
        return;
    }
    if (!rm.count(dst)) return;  // dead: result never used
    const PhysLoc& dst_loc = rm.at(dst);
    const PhysLoc& lhs_loc = rm.at(lhs);
    if (isX87(type)) {
        out << "\tfldt " << srcOperand(lhs_loc) << "\n";
        out << "\tfldt " << srcOperand(rm.at(rhs)) << "\n";
        out << "\t" << op << " %st, %st(1)\n";
        out << "\tfstpt " << srcOperand(dst_loc) << "\n";
        return;
    }
    const char* mov = movInstrForType(type);
    const PhysLoc& rhs_loc = rm.at(rhs);
    if (!dst_loc.isStack()) {
        // dst may share a dying operand's register: lhs's as is; rhs's only
        // for a commutative op, whose operands then swap.
        string dst_reg = sizedRegName(dst_loc.reg, type);
        const PhysLoc* first = &lhs_loc;
        const PhysLoc* second = &rhs_loc;
        if (!rhs_loc.isStack() && rhs_loc.reg == dst_loc.reg && (lhs_loc.isStack() || lhs_loc.reg != dst_loc.reg)) {
            BOOST_ASSERT(isCommutative(op));
            swap(first, second);
        }
        if (first->isStack() || first->reg != dst_loc.reg)
            out << "\t" << movInstr(type, srcOperand(*first), dst_reg) << " " << srcOperand(*first) << ", " << dst_reg << "\n";
        out << "\t" << op  << " " << srcOperand(*second) << ", " << dst_reg << "\n";
    } else {
        // Spilled dst: route through scratch to avoid mem-mem; a call's value
        // read in place from the scratch is not overwritten before it is read.
        string scratch = isFloat(type) ? "%xmm8" : sizedRegName("%rax", type);
        // LCOV_EXCL_START -- right after a call the caller-saved registers are free, so such a sum takes one
        if (!isFloat(type) && !rhs_loc.isStack() && rhs_loc.reg == X86Reg::RAX) {
            if (!isCommutative(op)) {
                out << "\t" << movInstr(type, srcOperand(rhs_loc), "%r11") << " " << scratch << ", " << sizedRegName("%r11", type) << "\n";
                out << "\t" << movInstr(type, srcOperand(lhs_loc), scratch) << " " << srcOperand(lhs_loc) << ", " << scratch << "\n";
                out << "\t" << op  << " " << sizedRegName("%r11", type) << ", " << scratch << "\n";
            } else {
                out << "\t" << op  << " " << srcOperand(lhs_loc) << ", " << scratch << "\n";
            }
            out << "\t" << mov << " " << scratch << ", " << srcOperand(dst_loc) << "\n";
            return;
        }
        // LCOV_EXCL_STOP
        out << "\t" << movInstr(type, srcOperand(lhs_loc), scratch) << " " << srcOperand(lhs_loc) << ", " << scratch << "\n";
        out << "\t" << op  << " " << srcOperand(rhs_loc) << ", " << scratch << "\n";
        out << "\t" << mov << " " << scratch << ", " << srcOperand(dst_loc) << "\n";
    }
}

// dst = base + index * scale + disp in one lea, where all are registers:
// whether it was emitted.
bool PlnX86CodeGen::emitLea(VReg dst, VReg base, VReg index, int scale, long long disp, VRegType type, const RegMap& rm)
{
    if (intWidth(type) < 4 || isFloat(type) || isX87(type)) return false;
    const PhysLoc& d = rm.at(dst);
    const PhysLoc& b = rm.at(base);
    if (d.isStack() || b.isStack()) return false;
    string addr = "(" + x86RegName(b.reg);
    if (index >= 0) {
        const PhysLoc& x = rm.at(index);
        if (x.isStack()) return false;
        addr += ", " + x86RegName(x.reg);
        if (scale != 1) addr += ", " + to_string(scale);
    }
    addr += ")";
    out << "\tlea" << (intWidth(type) == 8 ? "q " : "l ") << (disp ? to_string(disp) : "") << addr << ", "
        << sizedRegName(d.reg, type) << "\n";
    return true;
}

void PlnX86CodeGen::emitInstrAdd(const Add& a, const RegMap& rm)
{
    if (!rm.count(a.dst)) return;  // dead: result never used
    const PhysLoc& l = rm.at(a.lhs);
    const PhysLoc& r = rm.at(a.rhs);
    const PhysLoc& d = rm.at(a.dst);
    // In a register an operand is in, the two-address form needs no move.
    bool apart = d.isStack() || ((l.isStack() || l.reg != d.reg) && (r.isStack() || r.reg != d.reg));
    if (apart) {
        bool done = r.isImm ? emitLea(a.dst, a.lhs, -1, 1, r.imm, a.type, rm)
                  : l.isImm ? emitLea(a.dst, a.rhs, -1, 1, l.imm, a.type, rm)
                  : emitLea(a.dst, a.lhs, a.rhs, 1, 0, a.type, rm);
        if (done) return;
    }
    emitBinArith(addInstrForType(a.type), a.dst, a.lhs, a.rhs, a.type, rm);
}

void PlnX86CodeGen::emitInstrMul(const Mul& ml, const RegMap& rm)
{
    if (rm.count(ml.dst) && !isFloat(ml.type) && !isX87(ml.type)) {
        // By 3, 5 or 9: x + x * 2, 4 or 8.
        const PhysLoc& l = rm.at(ml.lhs);
        const PhysLoc& r = rm.at(ml.rhs);
        const PhysLoc& k = r.isImm ? r : l;
        VReg x = r.isImm ? ml.lhs : ml.rhs;
        if (k.isImm && (k.imm == 3 || k.imm == 5 || k.imm == 9) && emitLea(ml.dst, x, x, (int)k.imm - 1, 0, ml.type, rm))
            return;
    }
    if (isFloat(ml.type) || isX87(ml.type) || intWidth(ml.type) != 1) {
        emitBinArith(mulInstrForType(ml.type), ml.dst, ml.lhs, ml.rhs, ml.type, rm);
        return;
    }
    if (!rm.count(ml.dst)) return;  // dead: result never used
    // imulb has no 2-operand form. The product's low byte depends only on the
    // operands' low bytes, so a 32-bit multiply of zero-extended operands is exact.
    // rhs is loaded first so a dst sharing rhs's register cannot clobber it.
    const PhysLoc& dst_loc = rm.at(ml.dst);
    out << "\tmovzbl " << srcOperand(rm.at(ml.rhs)) << ", %r10d\n";
    string acc = dst_loc.isStack() ? "%eax" : sizedRegName(dst_loc.reg, VRegType::Int32); // LCOV_EXCL_BR_LINE
    out << "\tmovzbl " << srcOperand(rm.at(ml.lhs)) << ", " << acc << "\n";
    out << "\timull %r10d, " << acc << "\n";
    if (dst_loc.isStack())
        out << "\tmovb %al, " << srcOperand(dst_loc) << "\n";
}

void PlnX86CodeGen::emitIntDivMod(VReg dst, VReg lhs, VReg rhs, VRegType type, const char* result_reg, const RegMap& rm)
{
    if (!rm.count(dst)) return;  // dead: result never used
    const PhysLoc& lhs_loc = rm.at(lhs);
    const PhysLoc& rhs_loc = rm.at(rhs);
    const PhysLoc& dst_loc = rm.at(dst);
    int w = intWidth(type);
    bool sign = isSignedInt(type);
    const string mov = intMnemonic("mov", type);
    // Division clobbers %rax and %rdx, so rhs is moved out of them first.
    string rhs_src = srcOperand(rhs_loc);
    VRegType div_type = type;
    if (w < 4) {
        // 8/16-bit operands are divided at 32 bits: idivb leaves the remainder in %ah,
        // and int8 -128/-1 would raise #DE instead of wrapping.
        div_type = sign ? VRegType::Int32 : VRegType::Uint32;
        out << "\t" << extendMnemonic(sign, w, 4) << " " << rhs_src << ", %r10d\n";
        out << "\t" << extendMnemonic(sign, w, 4) << " " << srcOperand(lhs_loc) << ", %eax\n";
        rhs_src = "%r10d";
    } else {
        if (!rhs_loc.isStack() && (rhs_loc.reg == X86Reg::RAX || rhs_loc.reg == X86Reg::RDX)) {
            string r10 = sizedRegName("%r10", type);
            out << "\t" << mov << " " << rhs_src << ", " << r10 << "\n";
            rhs_src = r10;
        }
        out << "\t" << mov << " " << srcOperand(lhs_loc) << ", " << sizedRegName("%rax", type) << "\n";
    }
    if (sign)
        out << (w == 8 ? "\tcqto\n" : "\tcltd\n");
    else
        out << "\txorl %edx, %edx\n";
    out << "\t" << intMnemonic(sign ? "idiv" : "div", div_type) << " " << rhs_src << "\n";
    if (dst_loc.isStack() || x86RegName(dst_loc.reg) != result_reg)
        out << "\t" << mov << " " << sizedRegName(result_reg, type) << ", " << srcOperand(dst_loc) << "\n";
}

void PlnX86CodeGen::emitInstrMulHigh(const MulHigh& m, const RegMap& rm)
{
    if (!rm.count(m.dst)) return;  // dead: result never used
    const PhysLoc& rhs_loc = rm.at(m.rhs);
    const PhysLoc& dst_loc = rm.at(m.dst);
    // The one-operand form multiplies by %rax, leaving the high half in %rdx.
    // The rhs, the divisor's magic number, is never in %rax: only a call's
    // value read by an addition or a bitwise operation is.
    out << "\tmovq " << srcOperand(rm.at(m.lhs)) << ", %rax\n";
    out << "\t" << (isSignedInt(m.type) ? "imulq " : "mulq ") << srcOperand(rhs_loc) << "\n";
    if (dst_loc.isStack() || dst_loc.reg != X86Reg::RDX)
        out << "\tmovq %rdx, " << srcOperand(dst_loc) << "\n";
}

void PlnX86CodeGen::emitInstrDiv(const Div& dv, const RegMap& rm)
{
    if (isX87(dv.type)) {
        emitBinArith("fdivrp", dv.dst, dv.lhs, dv.rhs, dv.type, rm);
        return;
    }
    if (!isFloat(dv.type)) {
        emitIntDivMod(dv.dst, dv.lhs, dv.rhs, dv.type, "%rax", rm);
        return;
    }
    emitBinArith(dv.type == VRegType::Float32 ? "divss" : "divsd", dv.dst, dv.lhs, dv.rhs, dv.type, rm);
}

void PlnX86CodeGen::emitInstrMod(const Mod& md, const RegMap& rm)
{
    emitIntDivMod(md.dst, md.lhs, md.rhs, md.type, "%rdx", rm);
}

void PlnX86CodeGen::emitUnArith(const string& op, VReg dst, VReg src, VRegType type, const RegMap& rm)
{
    if (!rm.count(dst)) return;  // dead: result never used
    const PhysLoc& src_loc = rm.at(src);
    const PhysLoc& dst_loc = rm.at(dst);
    string mov = movInstrForType(type);
    if (!dst_loc.isStack()) {
        string dst_reg = sizedRegName(dst_loc.reg, type);
        if (src_loc.isStack() || src_loc.reg != dst_loc.reg)
            out << "\t" << mov << " " << srcOperand(src_loc) << ", " << dst_reg << "\n";
        out << "\t" << op  << " " << dst_reg << "\n";
    } else {
        // Spilled dst: route through scratch to avoid mem-mem.
        string scratch = sizedRegName("%rax", type);
        out << "\t" << mov << " " << srcOperand(src_loc) << ", " << scratch << "\n";
        out << "\t" << op  << " " << scratch << "\n";
        out << "\t" << mov << " " << scratch << ", " << srcOperand(dst_loc) << "\n";
    }
}

void PlnX86CodeGen::emitInstrNeg(const Neg& n, const RegMap& rm)
{
    if (!rm.count(n.dst)) return;  // dead: result never used
    if (isX87(n.type)) {
        out << "\tfldt " << srcOperand(rm.at(n.src)) << "\n";
        out << "\tfchs\n";
        out << "\tfstpt " << srcOperand(rm.at(n.dst)) << "\n";
        return;
    }
    if (isFloat(n.type)) {
        // float neg: flip sign bit via xorps/xorpd with mask in .rodata
        const PhysLoc& src_loc = rm.at(n.src);
        const PhysLoc& dst_loc = rm.at(n.dst);
        const char* mov  = movInstrForType(n.type);
        const char* xorI = (n.type == VRegType::Float32) ? "xorps" : "xorpd";
        const char* mask = (n.type == VRegType::Float32) ? ".neg_mask_f32" : ".neg_mask_f64";
        string reg = dst_loc.isStack() ? "%xmm8" : x86RegName(dst_loc.reg); // LCOV_EXCL_BR_LINE
        if (srcOperand(src_loc) != reg)
            out << "\t" << movInstr(n.type, srcOperand(src_loc), reg) << " " << srcOperand(src_loc) << ", " << reg << "\n";
        out << "\t" << xorI << " " << mask << "(%rip), " << reg << "\n";
        if (dst_loc.isStack())
            out << "\t" << mov  << " %xmm8, " << srcOperand(dst_loc) << "\n";
        return;
    }
    emitUnArith(negInstrForType(n.type), n.dst, n.src, n.type, rm);
}

void PlnX86CodeGen::emitInstrBitNot(const BitNot& n, const RegMap& rm)
{
    if (n.type == VRegType::Vec128) {
        if (!rm.count(n.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
        const PhysLoc& dst = rm.at(n.dst);
        string d = dst.isStack() ? "%xmm8" : x86RegName(dst.reg); // LCOV_EXCL_BR_LINE
        string src = packReg(n.src, "%xmm8", rm);
        if (src != d) out << "\tmovdqa " << src << ", " << d << "\n";
        out << "\tpxor " << byteSplat(255) << ", " << d << "\n";
        if (dst.isStack()) out << "\tmovdqu %xmm8, " << srcOperand(dst) << "\n";
        return;
    }
    emitUnArith(notInstrForType(n.type), n.dst, n.src, n.type, rm);
}

static const char* shiftMnemonic(ShiftOp op)
{
    switch (op) {
        case ShiftOp::Shl: return "shl";
        case ShiftOp::Shr: return "shr";
        case ShiftOp::Sar: return "sar";
        case ShiftOp::Rol: return "rol";
        case ShiftOp::Ror: return "ror";
    }
    return ""; // LCOV_EXCL_LINE
}

void PlnX86CodeGen::emitInstrShift(const Shift& s, const RegMap& rm)
{
    if (!rm.count(s.dst)) return;  // dead: result never used
    // The count must be in %cl, and %rcx may hold a live value: it is kept in
    // %r11 while the value is shifted in %r10.
    const char* mov = movInstrForType(s.type);
    string val = sizedRegName("%r10", s.type);
    out << "\t" << mov << " " << srcOperand(rm.at(s.lhs)) << ", " << val << "\n";
    out << "\tmovq %rcx, %r11\n";
    out << "\t" << mov << " " << srcOperand(rm.at(s.rhs)) << ", " << sizedRegName("%rcx", s.type) << "\n";
    // x86 takes the count modulo 32 below 64 bits, so 8/16-bit widths mask it
    // themselves; a rotation by 8 or 16 more turns a full circle.
    int w = intWidth(s.type);
    if (w < 4 && s.op != ShiftOp::Rol && s.op != ShiftOp::Ror)
        out << "\tandb $" << (w * 8 - 1) << ", %cl\n";
    out << "\t" << intMnemonic(shiftMnemonic(s.op), s.type) << " %cl, " << val << "\n";
    out << "\tmovq %r11, %rcx\n";
    out << "\t" << mov << " " << val << ", " << srcOperand(rm.at(s.dst)) << "\n";
}

void PlnX86CodeGen::emitInstrShiftImm(const ShiftImm& s, const RegMap& rm)
{
    emitUnArith(intMnemonic(shiftMnemonic(s.op), s.type) + " $" + to_string(s.count) + ",",
                s.dst, s.src, s.type, rm);
}

// %xmm8/%xmm9 are the emitter's scratch, never assigned to a VReg. Only the
// low 64 bits are the result, so lanes above them may hold anything.
void PlnX86CodeGen::emitInstrPackF32x2(const PackF32x2& p, const RegMap& rm)
{
    if (!rm.count(p.dst)) return;  // dead
    const PhysLoc& dst = rm.at(p.dst);
    const PhysLoc& lo = rm.at(p.lo);
    const PhysLoc& hi = rm.at(p.hi);
    // unpcklps reads a 16-byte aligned memory operand: hi comes in a register.
    string hiReg = hi.isStack() ? "%xmm9" : x86RegName(hi.reg); // LCOV_EXCL_BR_LINE
    if (hi.isStack())
        out << "\tmovss " << srcOperand(hi) << ", %xmm9\n";
    if (!dst.isStack() && (hi.isStack() || hi.reg != dst.reg)) {
        if (lo.isStack() || lo.reg != dst.reg)
            out << "\t" << movInstr(VRegType::Float32, srcOperand(lo), x86RegName(dst.reg)) << " " << srcOperand(lo) << ", " << x86RegName(dst.reg) << "\n";
        out << "\tunpcklps " << hiReg << ", " << x86RegName(dst.reg) << "\n";
        return;
    }
    out << "\t" << movInstr(VRegType::Float32, srcOperand(lo), "%xmm8") << " " << srcOperand(lo) << ", %xmm8\n";
    out << "\tunpcklps " << hiReg << ", %xmm8\n";
    out << "\tmovsd %xmm8, " << srcOperand(dst) << "\n";
}

void PlnX86CodeGen::emitInstrAbs(const Abs& a, const RegMap& rm)
{
    if (!rm.count(a.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(a.dst);
    bool f32 = a.type == VRegType::Float32;
    const char* mov = movInstrForType(a.type);
    string d = dst.isStack() ? "%xmm8" : x86RegName(dst.reg); // LCOV_EXCL_BR_LINE
    string s = srcOperand(rm.at(a.src));
    if (s != d)
        out << "\t" << movInstr(a.type, s, d) << " " << s << ", " << d << "\n";
    absMask[f32 ? 0 : 1] = true;
    out << (f32 ? "\tandps .LCabs32(%rip), " : "\tandpd .LCabs64(%rip), ") << d << "\n";
    if (dst.isStack())
        out << "\t" << mov << " %xmm8, " << srcOperand(dst) << "\n";
}

// The square root of a negative number is NaN, and C's function also sets
// errno for it: that rare path calls the function, keeping around the call
// the registers it may overwrite, so the usual path calls nothing.
void PlnX86CodeGen::emitInstrSqrt(const Sqrt& sq, const RegMap& rm)
{
    if (!rm.count(sq.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(sq.dst);
    const PhysLoc& src = rm.at(sq.src);
    bool f32 = sq.type == VRegType::Float32;
    const char* mov = movInstrForType(sq.type);
    // The rare path reads the operand again, so the result must not overwrite it.
    bool viaScratch = dst.isStack() || (!src.isStack() && src.reg == dst.reg);
    string d = viaScratch ? "%xmm8" : x86RegName(dst.reg); // LCOV_EXCL_BR_LINE
    string label = ".Lsqrt" + std::to_string(coldLabels++);
    // Like a conversion, it writes only the low element: see emitConvert.
    out << "\txorps " << d << ", " << d << "\n";
    out << (f32 ? "\tsqrtss " : "\tsqrtsd ") << srcOperand(src) << ", " << d << "\n";
    out << (f32 ? "\tucomiss " : "\tucomisd ") << d << ", " << d << "\n";
    out << "\tjp " << label << "\n";
    out << label << "_back:\n";
    if (viaScratch)
        out << "\t" << mov << " %xmm8, " << srcOperand(dst) << "\n";

    // %rsp moves below the part of the frame in the red zone and the saved
    // registers, to a 16-byte boundary for the call: without a frame pointer
    // and nothing reserved, %rsp is 8 off one.
    int misalign = !frame.hasFramePointer && frame.reserved == 0 ? 8 : 0;
    int saveBytes = sq.saved.size() * 8;
    int moved = (frame.redZone + saveBytes + 15) / 16 * 16 + misalign;
    X86Frame entryFrame = frame;
    frame.reserved += moved;
    cold << label << ":\n";
    if (moved)
        cold << "\tsubq $" << moved << ", %rsp\n";
    for (size_t k = 0; k < sq.saved.size(); k++)
        cold << (sq.saved[k] >= XMM0 ? "\tmovsd " : "\tmovq ") << x86RegName(sq.saved[k]) << ", " << k * 8 << "(%rsp)\n";
    if (srcOperand(src) != "%xmm0")
        cold << "\t" << movInstr(sq.type, srcOperand(src), "%xmm0") << " " << srcOperand(src) << ", %xmm0\n";
    cold << "\tcall " << sq.fallback << "\n";
    if (d != "%xmm0")
        cold << "\t" << movInstr(sq.type, "%xmm0", d) << " %xmm0, " << d << "\n";
    for (size_t k = 0; k < sq.saved.size(); k++)
        cold << (sq.saved[k] >= XMM0 ? "\tmovsd " : "\tmovq ") << k * 8 << "(%rsp), " << x86RegName(sq.saved[k]) << "\n";
    if (moved)
        cold << "\taddq $" << moved << ", %rsp\n";
    cold << "\tjmp " << label << "_back\n";
    frame = entryFrame;
}

// The memory operand of a byte repeated 16 times.
string PlnX86CodeGen::byteSplat(int byte)
{
    byteSplats.insert(byte);
    return ".LCbytes" + std::to_string(byte) + "(%rip)";
}

// The register of a Vec128, loaded into the scratch one from the stack: the
// SSE2 instructions read only aligned memory, which a stack slot is not.
string PlnX86CodeGen::packReg(VReg v, const char* scratch, const RegMap& rm)
{
    const PhysLoc& loc = rm.at(v);
    if (!loc.isStack()) return x86RegName(loc.reg);
    out << "\tmovdqu " << srcOperand(loc) << ", " << scratch << "\n";
    return scratch;
}

void PlnX86CodeGen::emitPackLogic(const string& op, VReg dst, VReg lhs, VReg rhs, const RegMap& rm)
{
    if (!rm.count(dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dstLoc = rm.at(dst);
    string d = dstLoc.isStack() ? "%xmm8" : x86RegName(dstLoc.reg); // LCOV_EXCL_BR_LINE
    string l = packReg(lhs, "%xmm8", rm), r = packReg(rhs, "%xmm9", rm);
    if (r == d) swap(l, r);
    if (l != d) out << "\tmovdqa " << l << ", " << d << "\n";
    out << "\t" << op << " " << r << ", " << d << "\n";
    if (dstLoc.isStack()) out << "\tmovdqu %xmm8, " << srcOperand(dstLoc) << "\n";
}

void PlnX86CodeGen::emitInstrSplat(const Splat& s, const RegMap& rm)
{
    if (!rm.count(s.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(s.dst);
    const PhysLoc& src = rm.at(s.src);
    string d = dst.isStack() ? "%xmm8" : x86RegName(dst.reg); // LCOV_EXCL_BR_LINE
    if (sizeOf(s.type) > 1) {
        bool wide = sizeOf(s.type) == 8;
        string from = srcOperand(src);
        if (from != d)
            out << "\t" << (isFloat(s.type) ? movInstr(s.type, from, d) : wide ? "movq" : "movd") << " " << from << ", " << d << "\n";
        out << (wide ? "\tpunpcklqdq " : "\tpshufd $0, ") << d << ", " << d << "\n";
    } else {
        out << "\tmovzbl " << srcOperand(PhysLoc{src.reg, VRegType::Uint8, src.stackOffset}) << ", %eax\n"; // LCOV_EXCL_BR_LINE
        out << "\tmovd %eax, " << d << "\n";
        out << "\tpunpcklbw " << d << ", " << d << "\n";
        out << "\tpshuflw $0, " << d << ", " << d << "\n";
        out << "\tpunpcklqdq " << d << ", " << d << "\n";
    }
    if (dst.isStack()) out << "\tmovdqu %xmm8, " << srcOperand(dst) << "\n";
}

static const char* packArithInstr(VRegType type, bool sub)
{
    if (type == VRegType::Float32) return sub ? "subps" : "addps";
    if (type == VRegType::Float64) return sub ? "subpd" : "addpd";
    if (intWidth(type) == 8) return sub ? "psubq" : "paddq";
    return sub ? "psubd" : "paddd";
}

void PlnX86CodeGen::emitInstrPackArith(const PackArith& a, const RegMap& rm)
{
    emitPackLogic(packArithInstr(a.type, a.sub), a.dst, a.lhs, a.rhs, rm);
}

// The mask of the first elements is read from the middle of 16 bytes set and 16
// clear; rhs ^ ((lhs ^ rhs) & mask) takes lhs's bits where it is set.
void PlnX86CodeGen::emitInstrPackKeep(const PackKeep& k, const RegMap& rm)
{
    if (!rm.count(k.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& lhs = rm.at(k.lhs);
    firstBytes = true;
    out << "\t" << (lhs.isStack() ? "movdqu " : "movdqa ") << srcOperand(lhs) << ", %xmm8\n";
    string rhs = packReg(k.rhs, "%xmm9", rm);
    out << "\tpxor " << rhs << ", %xmm8\n";
    out << "\tleaq 16+.LCfirst(%rip), %r10\n";
    out << "\tmovq " << srcOperand(rm.at(k.len)) << ", %r11\n\tnegq %r11\n";
    out << "\tmovdqu (%r10,%r11," << k.size << "), %xmm9\n";
    out << "\tpand %xmm9, %xmm8\n";
    rhs = packReg(k.rhs, "%xmm9", rm);
    out << "\tpxor " << rhs << ", %xmm8\n";
    const PhysLoc& dst = rm.at(k.dst);
    out << "\t" << (dst.isStack() ? "movdqu" : "movdqa") << " %xmm8, " << srcOperand(dst) << "\n";
}

void PlnX86CodeGen::emitInstrPackSum(const PackSum& s, const RegMap& rm)
{
    if (!rm.count(s.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const char* add = packArithInstr(s.type, false);
    string src = packReg(s.src, "%xmm9", rm);
    out << "\tpshufd $0xee, " << src << ", %xmm8\n";
    out << "\t" << add << " " << src << ", %xmm8\n";
    if (sizeOf(s.type) == 4) {
        out << "\tpshufd $0x55, %xmm8, %xmm9\n";
        out << "\t" << add << " %xmm9, %xmm8\n";
    }
    string dst = srcOperand(rm.at(s.dst));
    out << "\t" << (isFloat(s.type) ? movInstr(s.type, "%xmm8", dst) : intWidth(s.type) == 8 ? "movq" : "movd")
        << " %xmm8, " << dst << "\n";
}

// x <= c is where the lower of the two is x, and x >= c where the higher is.
void PlnX86CodeGen::emitPackCmp(VReg dst, VReg src, const string& with, PackCmpOp op, const RegMap& rm)
{
    if (!rm.count(dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dstLoc = rm.at(dst);
    const PhysLoc& srcLoc = rm.at(src);
    string s = srcOperand(srcLoc);
    string d = dstLoc.isStack() ? "%xmm8" : x86RegName(dstLoc.reg); // LCOV_EXCL_BR_LINE
    string x = d;
    out << "\t" << (srcLoc.isStack() ? "movdqu " : "movdqa ") << s << ", " << d << "\n";
    if (op != PackCmpOp::Eq) {
        out << "\t" << (op == PackCmpOp::Le ? "pminub " : "pmaxub ") << with << ", " << d << "\n";
        x = packReg(src, "%xmm9", rm);
    }
    out << "\tpcmpeqb " << (op == PackCmpOp::Eq ? with : x) << ", " << d << "\n";
    if (dstLoc.isStack()) out << "\tmovdqu %xmm8, " << srcOperand(dstLoc) << "\n";
}

// A short pack is made of two loads of 8, 4 or 2 bytes, as its elements allow, the first from the start
// and the second up to the end: the second, which overlaps the first for most
// lengths, is shifted to its place. It does not go through memory, where a
// 16-byte load has to wait for smaller stores.
void PlnX86CodeGen::emitInstrPackLoad(const PackLoad& p, const RegMap& rm)
{
    if (!rm.count(p.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(p.dst);
    string d = dst.isStack() ? "%xmm8" : x86RegName(dst.reg);
    string addr = indexedAddr(rm.at(p.base), rm.at(p.idx), p.size, 0);
    if (p.len < 0) {
        out << "\tmovdqu " << addr << ", " << d << "\n";
        if (dst.isStack()) out << "\tmovdqu %xmm8, " << srcOperand(dst) << "\n";
        return;
    }
    string len = srcOperand(rm.at(p.len));
    string label = ".Lpack" + std::to_string(coldLabels++);
    out << "\tcmpq $" << 16 / p.size << ", " << len << "\n";
    out << "\tjl " << label << "\n";
    out << "\tmovdqu " << addr << ", " << d << "\n";
    out << label << "_back:\n";
    if (dst.isStack()) out << "\tmovdqu %xmm8, " << srcOperand(dst) << "\n";

    string done = "\tmovq %r11, %rcx\n\tjmp " + label + "_back\n";
    cold << label << ":\n";
    cold << "\tleaq " << addr << ", %r10\n";
    cold << "\tmovq %rcx, %r11\n";
    if (len != "%rcx") cold << "\tmovq " << len << ", %rcx\n";
    if (p.size == 8) {
        cold << "\tmovq (%r10), " << d << "\n" << done;
        return;
    }
    if (p.size > 1) cold << "\tshll $2, %ecx\n";
    // The count of shrq is taken modulo 64, so -bits is 128 - bits; for 8
    // elements that is 0, and the high half repeats the low.
    cold << "\tcmpl $8, %ecx\n\tjl " << label << "_4\n";
    cold << "\tmovq (%r10), " << d << "\n\tmovq -8(%r10, %rcx), %rax\n";
    cold << "\tshll $3, %ecx\n\tnegl %ecx\n\tshrq %cl, %rax\n";
    cold << "\tmovq %rax, %xmm9\n\tpunpcklqdq %xmm9, " << d << "\n" << done;
    if (p.size > 1) {
        cold << label << "_4:\n\tmovd (%r10), " << d << "\n" << done;
        return;
    }
    for (int size : {4, 2}) {
        const char* mov = size == 4 ? "movl" : "movzwl";
        cold << label << "_" << size << ":\n";
        cold << "\tcmpl $" << size << ", %ecx\n\tjl " << label << "_" << size / 2 << "\n";
        cold << "\t" << mov << " (%r10), %eax\n\tmovd %eax, " << d << "\n";
        cold << "\t" << mov << " -" << size << "(%r10, %rcx), %eax\n";
        cold << "\tleal -" << size * 8 << "(,%rcx,8), %ecx\n\tshlq %cl, %rax\n";
        cold << "\tmovq %rax, %xmm9\n\tpor %xmm9, " << d << "\n" << done;
    }
    cold << label << "_1:\n";
    cold << "\tmovzbl (%r10), %eax\n\tmovd %eax, " << d << "\n" << done;
}

// Each byte of the pack becomes 0 for a range it is in, and something else for
// any other: x - lo, less hi - lo and stopping at 0. The least of these over
// the ranges is 0 for a byte in one of them.
void PlnX86CodeGen::emitInstrFindInRanges(const FindInRanges& f, const RegMap& rm)
{
    if (!rm.count(f.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    if (rangeSearch) {
        emitPcmpestri(f, rm);
        return;
    }
    string src = srcOperand(rm.at(f.src));
    const char* load = rm.at(f.src).isStack() ? "movdqu " : "movdqa ";
    auto op = [&](const char* name, int byte, const char* reg) {
        out << "\t" << name << " " << byteSplat(byte) << ", " << reg << "\n";
    };
    for (size_t k = 0; k < f.ranges.size(); k++) {
        const char* reg = k ? "%xmm9" : "%xmm8";
        auto [lo, hi] = f.ranges[k];
        out << "\t" << load << src << ", " << reg << "\n";
        if (lo) op("psubb", lo, reg);
        if (hi > lo) op("psubusb", hi - lo, reg);
        if (k) out << "\tpminub %xmm9, %xmm8\n";
    }
    out << "\tpxor %xmm9, %xmm9\n";
    out << "\tpcmpeqb %xmm9, %xmm8\n";
    emitFirstSet("%xmm8", f.dst, f.len, rm);
}

// The instruction gives 16 when it finds none, with the carry clear. It reads a
// stack slot as it is, unlike the others that need aligned memory.
void PlnX86CodeGen::emitPcmpestri(const FindInRanges& f, const RegMap& rm)
{
    const PhysLoc& dst = rm.at(f.dst);
    string count = f.len < 0 ? "$16" : srcOperand(rm.at(f.len));
    auto label = rangeLabels.emplace(f.ranges, ".LCranges" + std::to_string(rangeLabels.size())).first;
    out << "\tmovdqa " << label->second << "(%rip), %xmm8\n";
    out << "\tmovl $" << 2 * f.ranges.size() << ", %eax\n";
    out << "\tmovq " << count << ", %rdx\n";
    out << "\tpcmpestri $4, " << srcOperand(rm.at(f.src)) << ", %xmm8\n";
    if (f.len >= 0) out << "\tcmovncq " << count << ", %rcx\n";
    if (dst.isStack() || dst.reg != RCX) out << "\tmovq %rcx, " << srcOperand(dst) << "\n";
}

// The index of the first byte set in the mask register, or len, whose bit is
// set too and stands before what lies past the elements.
void PlnX86CodeGen::emitFirstSet(const string& mask, VReg dstReg, VReg len, const RegMap& rm)
{
    if (!rm.count(dstReg)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(dstReg);
    out << "\tpmovmskb " << mask << ", %eax\n";
    if (len < 0) {
        out << "\tbtsl $16, %eax\n";
        out << "\tbsfl %eax, " << (dst.isStack() ? "%eax" : sizedRegName(dst.reg, VRegType::Int32)) << "\n";
        if (dst.isStack()) out << "\tmovq %rax, " << srcOperand(dst) << "\n";
        return;
    }
    string count = srcOperand(rm.at(len));
    string at = rm.at(len).isStack() ? "%r11" : count;
    if (at != count) out << "\tmovq " << count << ", %r11\n";
    out << "\tbtsq " << at << ", %rax\n";
    out << "\tbsfq %rax, " << (dst.isStack() ? "%rax" : x86RegName(dst.reg)) << "\n";
    if (dst.isStack()) out << "\tmovq %rax, " << srcOperand(dst) << "\n";
}

// Sets the flags for (lhs op rhs) and returns the op they are read as. An
// unordered float comparison (a NaN) sets ZF, PF and CF, so '<' and '<=' are
// read as '>' and '>=' with the operands swapped, which CF makes false; '=='
// and '!=' are left for the reader to check PF too.
string PlnX86CodeGen::emitCompare(const string& op, VReg lhs, VReg rhs, VRegType type, const RegMap& rm, bool test)
{
    bool swap = (isFloat(type) || isX87(type)) && (op == "<" || op == "<=");
    const PhysLoc& lhs_loc = rm.at(swap ? rhs : lhs);
    const PhysLoc& rhs_loc = rm.at(swap ? lhs : rhs);
    if (isX87(type)) {
        // fucomip sets CF/ZF as ucomis* does, comparing %st (lhs) with %st(1) (rhs).
        out << "\tfldt " << srcOperand(rhs_loc) << "\n";
        out << "\tfldt " << srcOperand(lhs_loc) << "\n";
        out << "\tfucomip %st(1), %st\n";
        out << "\tfstp %st(0)\n";
    } else {
        // cmpX %rhs, lhs  →  flags = lhs - rhs
        // x86 disallows two memory operands: load lhs into scratch if spilled
        // lhs_operand is a register: an immediate, too, is loaded into the scratch.
        string lhs_operand;
        if (lhs_loc.isStack()) {
            string scratch = isFloat(type) ? "%xmm8" : sizedRegName("%rax", type); // LCOV_EXCL_BR_LINE
            out << "\t" << movInstr(type, srcOperand(lhs_loc), scratch) << " " << srcOperand(lhs_loc) << ", " << scratch << "\n";
            lhs_operand = scratch;
        } else {
            lhs_operand = srcOperand(lhs_loc);
        }
        // test sets the flags a comparison with 0 does: ZF and SF from the
        // value, CF and OF clear.
        string cmp = cmpInstrForType(type);
        string testOp = "test" + cmp.substr(3);
        if (test)
            out << "\t" << testOp << " " << srcOperand(rhs_loc) << ", " << lhs_operand << "\n";
        else if (rhs_loc.isImm && rhs_loc.imm == 0)
            out << "\t" << testOp << " " << lhs_operand << ", " << lhs_operand << "\n";
        else
            out << "\t" << cmp << " " << srcOperand(rhs_loc) << ", " << lhs_operand << "\n";
    }
    return !swap ? op : op == "<" ? ">" : ">=";
}

void PlnX86CodeGen::emitInstrCmp(const Cmp& cm, const RegMap& rm)
{
    if (!rm.count(cm.dst)) return;  // dead
    const PhysLoc& dst_loc = rm.at(cm.dst);
    string dst = dst_loc.isStack() ? srcOperand(dst_loc) : sizedRegName(dst_loc.reg, VRegType::Uint8);
    string op = emitCompare(cm.op, cm.lhs, cm.rhs, cm.type, rm);
    out << "\t" << setCCForOp(op, cm.type) << " " << dst << "\n";
    if ((isFloat(cm.type) || isX87(cm.type)) && (op == "==" || op == "!=")) {
        bool eq = op == "==";
        out << (eq ? "\tsetnp %al\n\tandb %al, " : "\tsetp %al\n\torb %al, ") << dst << "\n";
    }
}

void PlnX86CodeGen::emitInstrCmpJmp(const CmpJmp& cj, const RegMap& rm)
{
    string op = emitCompare(cj.op, cj.lhs, cj.rhs, cj.type, rm, cj.test);
    if ((isFloat(cj.type) || isX87(cj.type)) && (op == "==" || op == "!=")) {
        // Equal is ZF set with PF clear; unordered (PF set) counts as not equal.
        if ((op == "==") != cj.jumpIfFalse)
            out << "\tjp 1f\n\tje " << cj.label << "\n1:\n";
        else
            out << "\tjne " << cj.label << "\n\tjp " << cj.label << "\n";
        return;
    }
    // After the swap a float op is '>' or '>=', whose negation (jbe, jb) also
    // jumps when unordered.
    static const map<string, string> negated = {
        {"<", ">="}, {"<=", ">"}, {">", "<="}, {">=", "<"}, {"==", "!="}, {"!=", "=="} };
    string cc = setCCForOp(cj.jumpIfFalse ? negated.at(op) : op, cj.type);
    out << "\tj" << cc.substr(3) << " " << cj.label << "\n";
}

// cmov has no 8-bit form, no immediate source and no memory destination: a
// narrow value moves at 32 bits, its upper bits read by nothing, and the
// source and destination go through %r10 and %r11 where they must.
void PlnX86CodeGen::emitInstrCMov(const CMov& c, const RegMap& rm)
{
    VRegType wide = intWidth(c.type) < 4 ? VRegType::Int32 : c.type;
    string mov = movInstrForType(c.type);
    const PhysLoc& src = rm.at(c.src);
    const PhysLoc& dst = rm.at(c.dst);
    string srcOp;
    if (src.isImm || (src.isStack() && wide != c.type)) {
        out << "\t" << mov << " " << srcOperand(src) << ", " << sizedRegName("%r10", c.type) << "\n";
        srcOp = sizedRegName("%r10", wide);
    } else {
        srcOp = src.isStack() ? srcOperand(src) : sizedRegName(src.reg, wide);
    }
    string dstOp = sizedRegName(dst.isStack() ? "%r11" : x86RegName(dst.reg), wide); // LCOV_EXCL_BR_LINE
    if (dst.isStack())
        out << "\t" << mov << " " << srcOperand(dst) << ", " << sizedRegName("%r11", c.type) << "\n";
    string op = emitCompare(c.op, c.lhs, c.rhs, c.cmpType, rm);
    out << "\tcmov" << string(setCCForOp(op, c.cmpType)).substr(3) << " " << srcOp << ", " << dstOp << "\n";
    if (dst.isStack())
        out << "\t" << mov << " " << sizedRegName("%r11", c.type) << ", " << srcOperand(dst) << "\n";
}

void PlnX86CodeGen::emitInstrConvert(const Convert& c, const RegMap& rm)
{
    if (!rm.count(c.dst)) return;  // dead
    if (isX87(c.from) || isX87(c.to)) {
        emitX87Convert(c, rm);
        return;
    }
    const PhysLoc& dst_loc = rm.at(c.dst);
    bool dst_is_float = isFloat(c.to);
    if (dst_loc.isStack()) {
        // Spilled dst: convert into scratch register, then store to stack slot.
        // Float results use %xmm8 as scratch; integer results use %rax.
        string scratchBase = dst_is_float ? "%xmm8" : "%rax";
        emitConvert(scratchBase, rm.at(c.src), c.from, c.to);
        string scratch = dst_is_float ? scratchBase : sizedRegName(scratchBase, c.to);
        out << "\t" << movInstrForType(c.to) << " " << scratch << ", " << srcOperand(dst_loc) << "\n";
    } else {
        emitConvert(x86RegName(dst_loc.reg), rm.at(c.src), c.from, c.to);
    }
}

void PlnX86CodeGen::emitConvert(const string& dstBase, const PhysLoc& src, VRegType from, VRegType to)
{
    // Stack is a memory ref; register is sized by the requested type.
    auto srcAt = [&](VRegType t) -> string {
        if (src.isStack()) return srcOperand(src);
        return sizedRegName(src.reg, t);
    };
    // Destination is always a register; XMM register names ignore width.
    auto dstAt = [&](VRegType t) -> string {
        if (isFloat(t)) return dstBase;
        return sizedRegName(dstBase, t);
    };

    // Integer <-> integer, any width and signedness.
    if (!isFloat(from) && !isFloat(to)) {
        int fw = intWidth(from), tw = intWidth(to);
        if (tw <= fw) {
            // Narrowing, or same-width sign reinterpretation (e.g. int32<->uint32):
            // the bit pattern is unchanged, so just reference the low bits.
            out << "\t" << movInstrForType(to) << " " << srcAt(to) << ", " << dstAt(to) << "\n";
        } else if (fw == 4 && !isSignedInt(from)) {
            // No movzlq instruction exists: movl into the 32-bit destination
            // register implicitly zero-extends the upper 32 bits of the 64-bit register.
            // A uint32's register is zero-extended already.
            if (src.isStack() || x86RegName(src.reg) != dstBase)
                out << "\tmovl " << srcAt(from) << ", " << dstAt(VRegType::Int32) << "\n";
        } else {
            // Widening: extend according to the SOURCE's signedness (C semantics).
            out << "\t" << extendMnemonic(isSignedInt(from), fw, tw)
                << " " << srcAt(from) << ", " << dstAt(to) << "\n";
        }
        return;
    }

    // Float to integer conversion (truncation toward zero)
    if (isFloat(from) && !isFloat(to)) {
        if (to == VRegType::Uint64) { // LCOV_EXCL_BR_LINE
            // Unreachable: PlnVCodeGen lowers float-to-uint64 into a branch sequence.
            std::cerr << "PlnX86CodeGen: float-to-uint64 conversion must be lowered in PlnVCodeGen\n"; // LCOV_EXCL_LINE
            std::abort(); // LCOV_EXCL_LINE
        }
        // cvtt*2si has only 32-bit and 64-bit integer destination forms.
        // Uint8/16/32 use the 64-bit form: a uint32 above INT32_MAX would not
        // fit the signed 32-bit result of the 32-bit form. Int8/16 reuse the
        // 32-bit form and take their answer from the destination's low bits.
        bool use64 = (to == VRegType::Int64) || !isSignedInt(to);
        const char* cvt = (from == VRegType::Float64)
            ? (use64 ? "cvttsd2siq" : "cvttsd2sil")
            : (use64 ? "cvttss2siq" : "cvttss2sil");
        out << "\t" << cvt << " " << srcAt(from) << ", "
            << dstAt(use64 ? VRegType::Int64 : VRegType::Int32) << "\n";
        return;
    }
    // These write only the low element of the destination, so they would wait
    // for its last writer (in a loop, often the previous iteration's longest
    // computation); zeroing it first, which the CPU does at no cost, cuts that.
    if (src.isStack() || x86RegName(src.reg) != dstBase)
        out << "\txorps " << dstBase << ", " << dstBase << "\n";
    // Float precision conversion
    if (from == VRegType::Float32 && to == VRegType::Float64) {
        out << "\tcvtss2sd " << srcAt(from) << ", " << dstAt(to) << "\n"; return;
    }
    if (from == VRegType::Float64 && to == VRegType::Float32) {
        out << "\tcvtsd2ss " << srcAt(from) << ", " << dstAt(to) << "\n"; return;
    }
    // Integer to float conversion
    if (from == VRegType::Int32 && to == VRegType::Float64) {
        out << "\tcvtsi2sdl " << srcAt(from) << ", " << dstAt(to) << "\n"; return;
    }
    if (from == VRegType::Int64 && to == VRegType::Float64) {
        out << "\tcvtsi2sdq " << srcAt(from) << ", " << dstAt(to) << "\n"; return;
    }
    if (from == VRegType::Int32 && to == VRegType::Float32) {
        out << "\tcvtsi2ssl " << srcAt(from) << ", " << dstAt(to) << "\n"; return;
    }
    if (from == VRegType::Int64 && to == VRegType::Float32) {
        out << "\tcvtsi2ssq " << srcAt(from) << ", " << dstAt(to) << "\n"; return;
    }
    // Smaller signed integers: sign-extend to 64-bit via %rax, then convert.
    if ((from == VRegType::Int8 || from == VRegType::Int16) &&
        (to == VRegType::Float32 || to == VRegType::Float64)) {
        const char* sx  = (from == VRegType::Int8) ? "movsbq" : "movswq";
        const char* cvt = (to == VRegType::Float32) ? "cvtsi2ssq" : "cvtsi2sdq";
        out << "\t" << sx << " " << srcAt(from) << ", %rax\n";
        out << "\t" << cvt << " %rax, " << dstAt(to) << "\n";
        return;
    }
    // Unsigned integer to float conversion (uint8/16/32 fit in int64, so cvtsi2s*q is correct after zero-extension)
    if (from == VRegType::Uint8 && (to == VRegType::Float32 || to == VRegType::Float64)) {
        const char* cvt = (to == VRegType::Float32) ? "cvtsi2ssq" : "cvtsi2sdq";
        out << "\tmovzbq " << srcAt(from) << ", %rax\n";
        out << "\t" << cvt << " %rax, " << dstAt(to) << "\n";
        return;
    }
    if (from == VRegType::Uint16 && (to == VRegType::Float32 || to == VRegType::Float64)) {
        const char* cvt = (to == VRegType::Float32) ? "cvtsi2ssq" : "cvtsi2sdq";
        out << "\tmovzwq " << srcAt(from) << ", %rax\n";
        out << "\t" << cvt << " %rax, " << dstAt(to) << "\n";
        return;
    }
    if (from == VRegType::Uint32 && (to == VRegType::Float32 || to == VRegType::Float64)) {
        // movl zero-extends uint32 into %rax; result fits in int64, so cvtsi2s*q is correct.
        const char* cvt = (to == VRegType::Float32) ? "cvtsi2ssq" : "cvtsi2sdq";
        out << "\tmovl " << srcAt(from) << ", %eax\n";
        out << "\t" << cvt << " %rax, " << dstAt(to) << "\n";
        return;
    }
    // Abort unconditionally — do not rely on BOOST_ASSERT which is a no-op in release builds.
    // Unreachable: uint64-to-float is lowered in PlnVCodeGen, and every other
    // VRegType pair is handled by the branches above.
    std::cerr << "PlnX86CodeGen: unsupported conversion\n"; // LCOV_EXCL_LINE
    std::abort(); // LCOV_EXCL_LINE
}

// The x87 unit reads and writes only memory to exchange values with the other
// registers, so a register operand passes through the red zone below %rsp.
void PlnX86CodeGen::emitX87Convert(const Convert& c, const RegMap& rm)
{
    const PhysLoc& src = rm.at(c.src);
    const PhysLoc& dst = rm.at(c.dst);
    const string tmp = "-16(%rsp)";
    if (isX87(c.to)) {
        string s = srcOperand(src);
        if (isFloat(c.from)) {
            if (!src.isStack()) {
                out << "\t" << movInstrForType(c.from) << " " << s << ", " << tmp << "\n";
                s = tmp;
            }
            out << "\t" << (c.from == VRegType::Float32 ? "flds " : "fldl ") << s << "\n";
        } else {
            // fild reads a signed integer: narrower integers are first extended
            // to 64 bits, and a uint64 with its top bit set gets 2^64 added
            // (0x5f800000 as a flo32), exactly, as a flo80 holds 64 bits.
            int w = intWidth(c.from);
            if (w < 8) {
                if (w == 4 && !isSignedInt(c.from))
                    out << "\tmovl " << s << ", %eax\n";
                else
                    out << "\t" << extendMnemonic(isSignedInt(c.from), w, 8) << " " << s << ", %rax\n";
                out << "\tmovq %rax, " << tmp << "\n";
                s = tmp;
            } else if (!src.isStack()) {
                out << "\tmovq " << s << ", " << tmp << "\n";
                s = tmp;
            }
            out << "\tfildq " << s << "\n";
            if (c.from == VRegType::Uint64) {
                out << "\tcmpq $0, " << s << "\n";
                out << "\tjns 1f\n";
                out << "\tmovl $0x5f800000, -20(%rsp)\n";
                out << "\tfadds -20(%rsp)\n";
                out << "1:\n";
            }
        }
        out << "\tfstpt " << srcOperand(dst) << "\n";
        return;
    }
    out << "\tfldt " << srcOperand(src) << "\n";
    if (isFloat(c.to)) {
        const char* mov = movInstrForType(c.to);
        out << "\t" << (c.to == VRegType::Float32 ? "fstps " : "fstpl ") << tmp << "\n";
        string reg = dst.isStack() ? "%xmm8" : x86RegName(dst.reg); // LCOV_EXCL_BR_LINE
        out << "\t" << mov << " " << tmp << ", " << reg << "\n";
        if (dst.isStack())
            out << "\t" << mov << " %xmm8, " << srcOperand(dst) << "\n";
        return;
    }
    // Truncation toward zero; a narrower integer takes the low bits, as cvtt*2si does.
    out << "\tfisttpq " << tmp << "\n";
    string reg = dst.isStack() ? "%rax" : x86RegName(dst.reg); // LCOV_EXCL_BR_LINE
    out << "\tmovq " << tmp << ", " << reg << "\n";
    if (dst.isStack())
        out << "\t" << movInstrForType(c.to) << " " << sizedRegName("%rax", c.to) << ", " << srcOperand(dst) << "\n";
}
