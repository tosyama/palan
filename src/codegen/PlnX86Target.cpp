/// The x86-64 target description (System V ABI, Linux system calls).
///
/// @file PlnX86Target.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnX86Target.h"
#include <boost/assert.hpp>

using namespace std;

const string& x86RegName(PhysReg reg)
{
    static const string names[] = {
        "%rax", "%rcx", "%rdx", "%rbx", "%rsp", "%rbp", "%rsi", "%rdi",
        "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15",
        "%xmm0", "%xmm1", "%xmm2", "%xmm3", "%xmm4", "%xmm5", "%xmm6", "%xmm7",
        "%xmm8", "%xmm9", "%xmm10", "%xmm11", "%xmm12", "%xmm13", "%xmm14", "%xmm15",
    };
    BOOST_ASSERT(reg >= 0 && reg <= XMM15);
    return names[reg];
}

static const vector<PhysReg> syscallArgs = { RDI, RSI, RDX, R10, R8, R9 };

// The registers each instruction overwrites, as the emitters write it.
vector<PhysReg> x86Clobbers(const VInstr& instr)
{
    static const vector<PhysReg> callerSaved = {
        RAX, RCX, RDX, RSI, RDI, R8, R9, R10, R11,
        XMM0, XMM1, XMM2, XMM3, XMM4, XMM5, XMM6, XMM7,
        XMM8, XMM9, XMM10, XMM11, XMM12, XMM13, XMM14, XMM15 };
    if (holds_alternative<CallC>(instr) || holds_alternative<CallPln>(instr)) return callerSaved;
    // A return moves its values into the return registers one by one.
    if (holds_alternative<RetPln>(instr))
        return { RAX, RCX, RDX, RSI, RDI, R8, R9,
                 XMM0, XMM1, XMM2, XMM3, XMM4, XMM5, XMM6, XMM7 };
    // The kernel keeps all but %rax, %rcx and %r11; the arguments are moved into theirs first.
    if (auto* s = get_if<CallSys>(&instr)) {
        vector<PhysReg> regs = { RAX, RCX, R11 };
        regs.insert(regs.end(), syscallArgs.begin(), syscallArgs.begin() + s->args.size());
        return regs;
    }
    if (holds_alternative<Div>(instr) || holds_alternative<Mod>(instr)) return { RAX, RDX };
    if (holds_alternative<PackF32x2>(instr)) return { XMM8, XMM9 };
    if (holds_alternative<Label>(instr) || holds_alternative<BlockEnter>(instr)
            || holds_alternative<BlockLeave>(instr) || holds_alternative<Jmp>(instr)
            || holds_alternative<DeclVar>(instr))
        return {};
    // Most emitters go through %rax for a stack operand or a conversion.
    return { RAX };
}

const PlnTarget x86Target = {
    { RDI, RSI, RDX, RCX, R8, R9 },
    { XMM0, XMM1, XMM2, XMM3, XMM4, XMM5, XMM6, XMM7 },
    RAX,
    { RBX, R12, R13, R14, R15 },
    syscallArgs,
    { R10, R11 },
    { XMM10, XMM11, XMM12, XMM13, XMM14, XMM15 },
    x86Clobbers,
    // Not %rax (most emitters' scratch) nor %rdx (a C call's second return
    // register, copied out after the first).
    { RSI, RDI, R8, R9, RCX }
};
