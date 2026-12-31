/// x86-64 emission of the instructions on packs and masks.
///
/// @file PlnX86Pack.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnX86CodeGen.h"
#include "PlnX86Internal.h"

using namespace std;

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

static string packArithInstr(VRegType type, PackOp op)
{
    static const char* names[] = {"add", "sub", "mul", "div"};
    if (isFloat(type)) return names[(int)op] + string(type == VRegType::Float32 ? "ps" : "pd");
    if (op == PackOp::Mul) return "pmulld";
    int size = sizeOf(type);
    return string("p") + names[(int)op] + (size == 8 ? "q" : size == 4 ? "d" : "b");
}

// Runs ops, which overwrite the copies of lhs in %xmm8 and of rhs in %xmm9, and
// leave the result in the register they are given. For a dst on the stack that is
// one in use, whose value waits in dst's slot.
void PlnX86CodeGen::emitOnPackCopies(VReg dst, VReg lhs, VReg rhs, const RegMap& rm, const function<void(const string&)>& ops)
{
    if (!rm.count(dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& to = rm.at(dst);
    for (auto& [v, copy] : {pair{lhs, "%xmm8"}, {rhs, "%xmm9"}})
        out << "\t" << (rm.at(v).isStack() ? "movdqu " : "movdqa ") << srcOperand(rm.at(v)) << ", " << copy << "\n";
    if (!to.isStack()) return ops(x86RegName(to.reg));
    string slot = srcOperand(to);
    out << "\tmovdqu %xmm0, " << slot << "\n";
    ops("%xmm0");
    out << "\tmovdqa %xmm0, %xmm8\n\tmovdqu " << slot << ", %xmm0\n\tmovdqu %xmm8, " << slot << "\n";
}

void PlnX86CodeGen::emitInstrPackArith(const PackArith& a, const RegMap& rm)
{
    if (a.op != PackOp::Mul || isFloat(a.type) || sse42) {
        emitPackLogic(packArithInstr(a.type, a.op), a.dst, a.lhs, a.rhs, rm);
        return;
    }
    // Two multiplications give the products of the elements 0 and 2, and of 1 and 3.
    emitOnPackCopies(a.dst, a.lhs, a.rhs, rm, [&](const string& d) {
        out << "\tmovdqa %xmm8, " << d << "\n\tpmuludq %xmm9, " << d << "\n";
        out << "\tpsrlq $32, %xmm8\n\tpsrlq $32, %xmm9\n\tpmuludq %xmm9, %xmm8\n";
        out << "\tpshufd $8, " << d << ", " << d << "\n\tpshufd $8, %xmm8, %xmm8\n\tpunpckldq %xmm8, " << d << "\n";
    });
}

// An order of unsigned integers is that of signed ones with the highest bit of both flipped.
void PlnX86CodeGen::emitInstrPackCmp(const PackCmp& c, const RegMap& rm)
{
    int size = sizeOf(c.type);
    if (size == 1) {
        emitByteCmp(c.dst, c.lhs, packReg(c.rhs, "%xmm9", rm), c.op, rm);
        return;
    }
    if (isFloat(c.type)) {
        string op = c.op == PackCmpOp::Eq ? "cmpeq" : c.op == PackCmpOp::Ne ? "cmpneq" : c.op == PackCmpOp::Lt ? "cmplt" : "cmple";
        emitPackLogic(op + (size == 4 ? "ps" : "pd"), c.dst, c.lhs, c.rhs, rm);
        return;
    }
    bool halves = size == 8 && !sse42;
    if (c.op == PackCmpOp::Eq) {
        if (!halves) {
            emitPackLogic(size == 4 ? "pcmpeqd" : "pcmpeqq", c.dst, c.lhs, c.rhs, rm);
            return;
        }
        emitOnPackCopies(c.dst, c.lhs, c.rhs, rm, [&](const string& d) {
            out << "\tpcmpeqd %xmm9, %xmm8\n\tpshufd $0xb1, %xmm8, " << d << "\n\tpand %xmm8, " << d << "\n";
        });
        return;
    }
    bool isUnsigned = !isSignedInt(c.type);
    string greater = size == 4 ? "pcmpgtd" : "pcmpgtq";
    if (!isUnsigned && !halves) {
        emitPackLogic(greater, c.dst, c.lhs, c.rhs, rm);
        return;
    }
    if (isUnsigned) signBits[size == 8] = true;
    emitOnPackCopies(c.dst, c.lhs, c.rhs, rm, [&](const string& d) {
        if (isUnsigned)
            for (const char* reg : {"%xmm8", "%xmm9"})
                out << "\tpxor .LCsign" << 8 * size << "(%rip), " << reg << "\n";
        if (!halves) {
            out << "\t" << greater << " %xmm9, %xmm8\n\tmovdqa %xmm8, " << d << "\n";
            return;
        }
        // The sign of rhs - lhs, d here, turned where the subtraction overflows: d ^ ((rhs ^ lhs) & (rhs ^ d)).
        out << "\tmovdqa %xmm9, " << d << "\n\tpsubq %xmm8, " << d << "\n";
        out << "\tpxor %xmm9, %xmm8\n\tpxor " << d << ", %xmm9\n\tpand %xmm9, %xmm8\n\tpxor %xmm8, " << d << "\n";
        out << "\tpsrad $31, " << d << "\n\tpshufd $0xf5, " << d << ", " << d << "\n";
    });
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

void PlnX86CodeGen::emitInstrPackSelect(const PackSelect& s, const RegMap& rm)
{
    if (!rm.count(s.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    // rhs ^ ((lhs ^ rhs) & mask), as in a PackKeep.
    const PhysLoc& lhs = rm.at(s.lhs);
    out << "\t" << (lhs.isStack() ? "movdqu " : "movdqa ") << srcOperand(lhs) << ", %xmm8\n";
    string rhs = packReg(s.rhs, "%xmm9", rm);
    out << "\tpxor " << rhs << ", %xmm8\n";
    string mask = packReg(s.mask, "%xmm9", rm);
    out << "\tpand " << mask << ", %xmm8\n";
    rhs = packReg(s.rhs, "%xmm9", rm);
    const PhysLoc& dst = rm.at(s.dst);
    if (!dst.isStack() && !rm.at(s.rhs).isStack() && dst.reg == rm.at(s.rhs).reg) {
        out << "\tpxor %xmm8, " << rhs << "\n";
        return;
    }
    out << "\tpxor " << rhs << ", %xmm8\n";
    out << "\t" << (dst.isStack() ? "movdqu" : "movdqa") << " %xmm8, " << srcOperand(dst) << "\n";
}

// A short pack goes in pieces of 8, 4, 2 and 1 bytes, for the bits of its length.
void PlnX86CodeGen::emitInstrPackStore(const PackStore& p, const RegMap& rm)
{
    string src = packReg(p.src, "%xmm8", rm);
    string addr = indexedAddr(rm.at(p.base), rm.at(p.idx), p.size, 0);
    if (p.len < 0) {
        out << "\tmovdqu " << src << ", " << addr << "\n";
        return;
    }
    string len = srcOperand(rm.at(p.len));
    string label = ".Lpack" + std::to_string(coldLabels++);
    out << "\tcmpq $" << 16 / p.size << ", " << len << "\n";
    out << "\tjl " << label << "\n";
    out << "\tmovdqu " << src << ", " << addr << "\n";
    out << label << "_back:\n";

    cold << label << ":\n";
    cold << "\tleaq " << addr << ", %r10\n";
    if (p.size == 8) {
        cold << "\tmovq " << src << ", (%r10)\n\tjmp " << label << "_back\n";
        return;
    }
    cold << "\tmovq " << len << ", %r11\n";
    if (src != "%xmm8") cold << "\tmovdqa " << src << ", %xmm8\n";
    for (int bytes = 8; bytes >= p.size; bytes /= 2) {
        string next = bytes == p.size ? label + "_back" : label + "_" + std::to_string(bytes / 2);
        if (bytes < 8) cold << label << "_" << bytes << ":\n";
        cold << "\ttestl $" << bytes / p.size << ", %r11d\n\tje " << next << "\n";
        if (bytes >= 4) cold << "\t" << (bytes == 8 ? "movq" : "movd") << " %xmm8, (%r10)\n";
        else cold << "\tmovd %xmm8, %eax\n\t" << (bytes == 2 ? "movw %ax" : "movb %al") << ", (%r10)\n";
        if (bytes == p.size) cold << "\tjmp " << next << "\n";
        else cold << "\tpsrldq $" << bytes << ", %xmm8\n\taddq $" << bytes << ", %r10\n";
    }
}

// Integers added wider than they are become two 64-bit sums first.
void PlnX86CodeGen::emitInstrPackSum(const PackSum& s, const RegMap& rm)
{
    if (!rm.count(s.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    string src = packReg(s.src, "%xmm9", rm);
    string dst = srcOperand(rm.at(s.dst));
    if (sizeOf(s.sumType) > sizeOf(s.type)) {
        // Signed integers without pmovsxdq are added with 2^31 more each.
        bool biased = s.type == VRegType::Int32 && !sse42;
        if (sizeOf(s.type) == 1) {
            out << "\tpxor %xmm8, %xmm8\n\tpsadbw " << src << ", %xmm8\n";
        } else if (sse42) {
            const char* widen = s.type == VRegType::Int32 ? "\tpmovsxdq " : "\tpmovzxdq ";
            out << widen << src << ", %xmm8\n\tpshufd $0xee, " << src << ", %xmm9\n";
            out << widen << "%xmm9, %xmm9\n\tpaddq %xmm9, %xmm8\n";
        } else {
            out << "\tmovdqa " << src << ", %xmm8\n";
            if (biased) {
                signBits[0] = true;
                out << "\tpxor .LCsign32(%rip), %xmm8\n";
            }
            out << "\tmovdqa %xmm8, %xmm9\n\tpsrlq $32, %xmm8\n";
            out << "\tpsllq $32, %xmm9\n\tpsrlq $32, %xmm9\n\tpaddq %xmm9, %xmm8\n";
        }
        out << "\tpshufd $0xee, %xmm8, %xmm9\n\tpaddq %xmm9, %xmm8\n";
        if (biased) out << "\tmovabsq $-8589934592, %rax\n\tmovq %rax, %xmm9\n\tpaddq %xmm9, %xmm8\n";
        out << "\tmovq %xmm8, " << dst << "\n";
        return;
    }
    string add = packArithInstr(s.type, PackOp::Add);
    out << "\tpshufd $0xee, " << src << ", %xmm8\n";
    out << "\t" << add << " " << src << ", %xmm8\n";
    if (sizeOf(s.type) == 4) {
        out << "\tpshufd $0x55, %xmm8, %xmm9\n";
        out << "\t" << add << " %xmm9, %xmm8\n";
    }
    out << "\t" << (isFloat(s.type) ? movInstr(s.type, "%xmm8", dst) : intWidth(s.type) == 8 ? "movq" : "movd")
        << " %xmm8, " << dst << "\n";
}

// x <= c is where the lower of the two is x, and x >= c where the higher is.
void PlnX86CodeGen::emitByteCmp(VReg dst, VReg src, const string& with, PackCmpOp op, const RegMap& rm)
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
    if (sse42) {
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
    emitFirstSet("%xmm8", f.dst, f.len, 1, rm);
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

// Takes a bit from each element of a mask of the size to an integer register.
static const char* movMask(int size)
{
    return size == 1 ? "\tpmovmskb " : size == 4 ? "\tmovmskps " : "\tmovmskpd ";
}

void PlnX86CodeGen::emitInstrMaskBits(const MaskBits& m, const RegMap& rm)
{
    if (!rm.count(m.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(m.dst);
    string src = packReg(m.src, "%xmm8", rm);
    bool direct = m.len < 0 && !dst.isStack();
    string bits = direct ? sizedRegName(dst.reg, VRegType::Uint32) : "%eax";
    out << movMask(m.size) << src << ", " << bits << "\n";
    if (direct) return;
    if (m.len >= 0) {
        // Every bit below the one at len.
        const PhysLoc& len = rm.at(m.len);
        string at = len.isStack() ? "%r10" : srcOperand(len);
        if (len.isStack()) out << "\tmovq " << srcOperand(len) << ", %r10\n";
        out << "\txorl %r11d, %r11d\n\tbtsq " << at << ", %r11\n\tdecl %r11d\n\tandl %r11d, %eax\n";
    }
    out << "\tmovl %eax, " << srcOperand(PhysLoc{dst.reg, VRegType::Uint32, dst.stackOffset}) << "\n"; // LCOV_EXCL_BR_LINE
}

void PlnX86CodeGen::emitInstrLowestBit(const LowestBit& b, const RegMap& rm)
{
    if (!rm.count(b.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(b.dst);
    const PhysLoc& src = rm.at(b.src);
    out << "\tbsfl " << srcOperand(PhysLoc{src.reg, VRegType::Uint32, src.stackOffset}) << ", " // LCOV_EXCL_BR_LINE
        << (dst.isStack() ? "%eax" : sizedRegName(dst.reg, VRegType::Uint32)) << "\n";
    if (dst.isStack()) out << "\tmovq %rax, " << srcOperand(dst) << "\n";
}

// The index of the first element set in the mask register, or len, whose bit is
// set too and stands before what lies past the elements.
void PlnX86CodeGen::emitFirstSet(const string& mask, VReg dstReg, VReg len, int size, const RegMap& rm)
{
    if (!rm.count(dstReg)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& dst = rm.at(dstReg);
    out << movMask(size) << mask << ", %eax\n";
    if (len < 0) {
        out << "\tbtsl $" << 16 / size << ", %eax\n";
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
