/// x86-64 call emission: C calls, Palan calls, raw Linux syscalls, and Palan
/// returns (ABI argument shuffling and return-value placement).
///
/// @file PlnX86Call.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <algorithm>
#include "PlnX86CodeGen.h"
#include "PlnX86Internal.h"

using namespace std;

// One leg of a register-argument shuffle: move `srcOperand` (a register or memory
// operand) into the physical register `dstBase`. `srcBase` is the source's register
// base name when the source is itself a register (empty for a memory operand), used
// to detect when one move's destination is needed as another move's source.
struct RegMove {
    string      movInstr;
    VRegType    type;
    string      srcOperand;
    string      srcBase;
    string      dstBase;
    string      dstSized;
};

// SysV leaves the bits above a narrow (<32-bit) argument unspecified, but gcc
// callers extend it to 32 bits and clang-compiled callees rely on that.
static bool isNarrowInt(VRegType t) { return intWidth(t) < 4; }

static RegMove makeIntArgMove(const PhysLoc& src_loc, const string& dstBase, const X86Frame& frame)
{
    VRegType t = src_loc.type;
    bool narrow = isNarrowInt(t);
    // A narrow immediate is extended already: its value is what 32 bits hold.
    string mov = !narrow ? movInstrForType(t)
               : src_loc.isImm ? "movl" : extendMnemonic(isSignedInt(t), intWidth(t), 4);
    return RegMove{ // LCOV_EXCL_BR_LINE
        mov, t,
        srcOperand(src_loc, frame), src_loc.isStack() ? "" : x86RegName(src_loc.reg),
        dstBase, sizedRegName(dstBase, narrow ? VRegType::Int32 : t)
    };
}

static void emitIntStackArg(ostream& out, const PhysLoc& src_loc, int offset, const X86Frame& frame)
{
    VRegType t = src_loc.type;
    string src = srcOperand(src_loc, frame);
    if (isNarrowInt(t) && src_loc.isImm) {
        out << "\tmovl " << src << ", " << offset << "(%rsp)\n";
        return;
    }
    if (isNarrowInt(t)) {
        out << "\t" << extendMnemonic(isSignedInt(t), intWidth(t), 4) << " " << src << ", %r10d\n";
        out << "\tmovl %r10d, " << offset << "(%rsp)\n";
        return;
    }
    const char* mov = movInstrForType(t);
    if (src_loc.isStack() && !src_loc.isImm) {
        string scratch = sizedRegName("%r10", t);
        out << "\t" << mov << " " << src << ", " << scratch << "\n";
        src = scratch;
    }
    out << "\t" << mov << " " << src << ", " << offset << "(%rsp)\n";
}

// Sequence a set of moves into distinct physical registers so that no move clobbers
// a register another pending move still needs to read from. A naive argument-order
// pass breaks whenever a source register coincides with an earlier argument's
// destination register -- e.g. `g(b, a)` where parameters a/b are homed at %rdi/%rsi
// respectively: moving b into %rdi (position 0) would destroy a's value before it is
// read for position 1. Moves whose destination nothing else needs are emitted
// immediately; any remaining moves form a cycle, broken by stashing one destination's
// live value in a scratch register of its class before it is overwritten.
static void emitSafeRegMoves(ostream& out, vector<RegMove> moves)
{
    vector<bool> done(moves.size(), false);
    size_t remaining = moves.size();
    while (remaining > 0) {
        bool progress = false;
        for (size_t i = 0; i < moves.size(); i++) {
            if (done[i]) continue;
            bool needed = false;
            for (size_t j = 0; j < moves.size(); j++) {
                if (j == i || done[j]) continue;
                if (!moves[j].srcBase.empty() && moves[j].srcBase == moves[i].dstBase) { needed = true; break; }
            }
            if (!needed) {
                if (moves[i].srcOperand != moves[i].dstSized) {
                    const RegMove& m = moves[i];
                    string mov = isFloat(m.type) ? movInstr(m.type, m.srcOperand, m.dstSized) : m.movInstr;
                    out << "\t" << mov << " " << m.srcOperand << ", " << m.dstSized << "\n";
                }
                done[i] = true;
                remaining--;
                progress = true;
            }
        }
        if (!progress) {
            size_t i = 0;
            while (done[i]) i++;
            string scratch = moves[i].dstBase.rfind("%xmm", 0) == 0 ? "%xmm8" : "%r11";
            out << "\tmovq " << moves[i].dstBase << ", " << scratch << "\n";
            for (size_t j = 0; j < moves.size(); j++) {
                if (done[j] || moves[j].srcBase != moves[i].dstBase) continue;
                moves[j].srcBase    = scratch;
                moves[j].srcOperand = sizedRegName(scratch, moves[j].type);
            }
        }
    }
}

// SysV argument marshalling shared by C and Palan calls: each class takes its
// own register sequence, and overflow of either class goes to the stack in
// argument order. Returns the stack space reserved (to release after the call)
// and sets nFloatArgs to the float-class count (for C variadic %al).
// A callee pointer joins the register shuffle into %rax, which is no argument
// register and no stack argument's scratch, so no argument move overwrites it
// before it is read.
int PlnX86CodeGen::emitCallArgs(const vector<VReg>& args, const RegMap& rm, int& nFloatArgs,
                                const PhysLoc* callee, const vector<StructArgSpan>& structArgs)
{
    vector<VRegType> types;
    for (auto vr : args) types.push_back(rm.at(vr).type);
    vector<int> slots = placeCallArgs(types, structArgs, (int)x86Target.intArgs.size(),
                                      (int)x86Target.floatArgs.size());
    int stack_space;
    vector<int> offsets = placeStackArgs(types, structArgs, slots, stack_space);
    if (stack_space > 0)
        out << "\tsubq $" << stack_space << ", %rsp\n";
    // Without a frame pointer the frame is addressed from %rsp, which has just moved.
    X86Frame entryFrame = frame;
    if (!frame.hasFramePointer) frame.reserved += stack_space;
    // Int register-destined args are queued (see emitSafeRegMoves below) rather
    // than emitted here in argument order, and stack-destined args are still
    // emitted immediately: since no register move has been emitted yet at that
    // point, a stack arg whose source happens to be a register is read safely
    // regardless of which position that register is also a destination for.
    vector<RegMove> intMoves, fltMoves;
    int n_flt_regs_used = 0;
    for (size_t k = 0; k < args.size(); k++) {
        const PhysLoc& src_loc = rm.at(args[k]);
        bool is_flt = isFloat(src_loc.type);
        if (is_flt && slots[k] >= 0) {
            string xmm = x86RegName(x86Target.floatArgs[slots[k]]);
            n_flt_regs_used++;
            fltMoves.push_back(RegMove{movInstrForType(src_loc.type), src_loc.type, srcOperand(src_loc), // LCOV_EXCL_BR_LINE
                                       src_loc.isStack() ? "" : x86RegName(src_loc.reg), xmm, xmm});
        } else if (!is_flt && slots[k] >= 0) {
            intMoves.push_back(makeIntArgMove(src_loc, x86RegName(x86Target.intArgs[slots[k]]), frame));
        } else {
            int offset = offsets[k];
            if (isX87(src_loc.type)) {
                out << "\tmovdqu " << srcOperand(src_loc) << ", %xmm8\n";
                out << "\tmovdqu %xmm8, " << offset << "(%rsp)\n";
            } else if (is_flt) {
                const char* mov = movInstrForType(src_loc.type);
                if (src_loc.isStack()) {
                    out << "\t" << mov << " " << srcOperand(src_loc) << ", %xmm8\n";
                    out << "\t" << mov << " %xmm8, " << offset << "(%rsp)\n";
                } else {
                    out << "\t" << mov << " " << srcOperand(src_loc) << ", " << offset << "(%rsp)\n";
                }
            } else {
                emitIntStackArg(out, src_loc, offset, frame);
            }
        }
    }
    if (callee) intMoves.push_back(makeIntArgMove(*callee, "%rax", frame));
    emitSafeRegMoves(out, fltMoves);
    emitSafeRegMoves(out, intMoves);
    frame = entryFrame;
    nFloatArgs = n_flt_regs_used;
    return stack_space;
}

void PlnX86CodeGen::emitInstrCallC(const CallC& i, const RegMap& rm)
{
    int flt_idx;
    int stack_space = emitCallArgs(i.args, rm, flt_idx, i.callee ? &rm.at(*i.callee) : nullptr, i.structArgs);
    emitCallC(i.name, i.variadic ? flt_idx : -1, i.callee.has_value());
    if (stack_space > 0)
        out << "\taddq $" << stack_space << ", %rsp\n";
    emitRetMoves(i.dsts, i.retTypes, x86RetRegs(i.retTypes, true), rm);
}

// Moves a call's values from the registers they came back in to their
// destinations: stack ones first (they only read), then the register ones as
// a hazard-safe shuffle, since a destination may be another value's return
// register.
void PlnX86CodeGen::emitRetMoves(const vector<VReg>& dsts, const vector<VRegType>& types,
                                 const vector<PhysReg>& regs, const RegMap& rm)
{
    vector<RegMove> moves;
    for (size_t j = 0; j < dsts.size(); j++) {
        if (regs[j] == NoReg) {
            emitX87RetStore(dsts[j], rm);
            continue;
        }
        if (!rm.count(dsts[j])) continue;  // dead: result never used
        const PhysLoc& dst = rm.at(dsts[j]);
        VRegType t = types[j];
        string src_reg = sizedRegName(regs[j], t);
        if (dst.isStack())
            out << "\t" << movInstrForType(t) << " " << src_reg << ", " << srcOperand(dst) << "\n";
        else
            moves.push_back(RegMove{movInstrForType(t), t, src_reg, x86RegName(regs[j]), x86RegName(dst.reg), sizedRegName(dst.reg, t)}); // LCOV_EXCL_BR_LINE
    }
    emitSafeRegMoves(out, moves);
}

// A flo80 returned in %st is popped off the x87 stack even when nothing uses it.
void PlnX86CodeGen::emitX87RetStore(VReg dst, const RegMap& rm)
{
    if (rm.count(dst))
        out << "\tfstpt " << srcOperand(rm.at(dst)) << "\n";
    else
        out << "\tfstp %st(0)\n";
}

void PlnX86CodeGen::emitInstrCallPln(const CallPln& c, const RegMap& rm)
{
    int n_flt;
    int stack_space = emitCallArgs(c.args, rm, n_flt);
    out << "\tcall " << c.name << "\n";
    if (stack_space > 0)
        out << "\taddq $" << stack_space << ", %rsp\n";
    emitRetMoves(c.dsts, c.retTypes, x86RetRegs(c.retTypes, c.sysvRet), rm);
}

// A raw Linux syscall: number in %rax, arguments in the syscall ABI's own
// register table (%r10 in 4th position, not %rcx), and the kernel's raw %rax
// result (a negative value is -errno, deliberately not translated). palan-sa
// rejects more than 6 parameters, float parameters/returns and multi-value
// returns, so there is no stack-overflow, XMM or multi-destination path to
// mirror from emitInstrCallC.
void PlnX86CodeGen::emitInstrCallSys(const CallSys& c, const RegMap& rm)
{
    BOOST_ASSERT(c.args.size() <= x86Target.syscallArgs.size());
    BOOST_ASSERT(c.dsts.size() <= 1);

    // Slot 3 is %r10, left unbound by PlnRegAlloc as emitter scratch
    // (PlnTarget::scratch) -- which is also why queueing its move with the rest
    // is hazard-free: no allocated VReg lives in %r10 or %r11, so no pending
    // move can be sourced from either.
    vector<RegMove> intMoves;
    for (int j = 0; j < (int)c.args.size(); j++)
        intMoves.push_back(makeIntArgMove(rm.at(c.args[j]), x86RegName(x86Target.syscallArgs[j]), frame));
    emitSafeRegMoves(out, intMoves);

    // Loaded after the shuffle: %rax is allocatable (PlnRegAlloc binds a single
    // return value there), so it must not be written while an argument may
    // still be read from it. movl keeps the immediate in the 32-bit form
    // (palan-sa caps the number at UINT32_MAX) and zeroes the rest of %rax,
    // which the kernel's entry path range-checks in full.
    emitMovImm("%eax", false, VRegType::Int32, c.num);
    out << "\tsyscall\n";

    if (c.dsts.size() == 1 && rm.count(c.dsts[0])) {
        const PhysLoc& dst = rm.at(c.dsts[0]);
        string rax = sizedRegName("%rax", c.retTypes[0]);
        string d   = srcOperand(dst);
        if (rax != d)
            out << "\t" << movInstr(c.retTypes[0], rax, d) << " " << rax << ", " << d << "\n";
    }
}

void PlnX86CodeGen::emitInstrRetPln(const RetPln& r, const RegMap& rm, const RegAllocResult& ra)
{
    vector<PhysReg> regs = x86RetRegs(r.types, r.sysvRet);
    vector<RegMove> moves;
    for (int j = 0; j < (int)r.rets.size(); j++) {
        const PhysLoc& src = rm.at(r.rets[j]);
        if (regs[j] == NoReg) {
            out << "\tfldt " << srcOperand(src) << "\n";
            continue;
        }
        string dst = x86RegName(regs[j]);
        moves.push_back(RegMove{movInstrForType(r.types[j]), r.types[j], srcOperand(src), // LCOV_EXCL_BR_LINE
                                src.isStack() ? "" : x86RegName(src.reg), dst, sizedRegName(dst, r.types[j])});
    }
    emitSafeRegMoves(out, moves);
    if (!frame.built) {
        out << "\tret\n";
        return;
    }
    int saved = ra.usedCalleeSaved.size();
    if (frame.pushed) {
        if (frame.reserved > saved * 8)
            out << "\taddq $" << frame.reserved - saved * 8 << ", %rsp\n";
        for (int i = saved - 1; i >= 0; i--)
            out << "\tpopq " << x86RegName(ra.usedCalleeSaved[i]) << "\n";
        out << "\tret\n";
        return;
    }
    for (int i = saved - 1; i >= 0; i--)
        out << "\tmovq " << frame.slot(-(i + 1) * 8) << ", " << x86RegName(ra.usedCalleeSaved[i]) << "\n";
    if (frame.hasFramePointer)
        out << "\tleave\n";
    else if (frame.reserved)
        out << "\taddq $" << frame.reserved << ", %rsp\n";
    out << "\tret\n";
}

// nFloatArgs: for a variadic callee, the count of float arguments in
// registers, which %al carries; -1 for any other. indirect: the callee
// pointer is in %rax (see emitCallArgs).
void PlnX86CodeGen::emitCallC(const string& name, int nFloatArgs, bool indirect)
{
    string target = indirect ? "*%rax" : name; // LCOV_EXCL_BR_LINE
    if (nFloatArgs >= 0) {
        // A variadic function cannot be a function pointer, so %al is free.
        BOOST_ASSERT(!indirect);
        if (nFloatArgs == 0)
            out << "\txorl %eax, %eax\n";
        else
            out << "\tmovl $" << nFloatArgs << ", %eax\n";
    }
    out << "\tcall " << target << "\n";
}
