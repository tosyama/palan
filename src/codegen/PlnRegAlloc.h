/// Virtual register allocator.
///
/// @file PlnRegAlloc.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <map>
#include <string>
#include <vector>
#include "PlnVProg.h"

using std::map;
using std::string;
using std::vector;

// Physical register location: either a physical register or a stack slot.
//   base non-empty → register (64-bit name, e.g. "%rdi")
//   base empty     → stack slot; stackOffset is the %rbp-relative offset (e.g. -8)
struct PhysLoc {
    string   base;           // 64-bit base name; empty if stack slot
    VRegType type;
    int      stackOffset = 0;  // valid when base is empty
    // A float value kept in a (caller-saved) XMM register across a call is
    // also stored here after each write, and reloaded from here after each call.
    int      homeOffset = 0;   // 0: no home slot
    bool isStack() const { return base.empty(); }
};

using RegMap = map<VReg, PhysLoc>;

struct RegAllocResult {
    // Parameter remapped from its argument register to a callee-saved register or stack slot.
    // X86CodeGen emits a move from srcArgReg to dst at function entry.
    struct ParamCopy {
        string   srcArgReg;  // 64-bit argument register base name (e.g. "%rsi")
        PhysLoc  dst;
        VRegType type;
    };

    RegMap regMap;
    int    frameSize;          // bytes to reserve on stack (0 if no spills/callee-saves needed)
    vector<string>    usedCalleeSaved;  // callee-saved regs used, in allocation order
    vector<ParamCopy> paramCopies;      // params moved from arg regs due to call-crossing
    vector<int>       frameBlockOffsets;  // %rbp offset of each VFunc::frameBlocks entry
    map<int, vector<VReg>> storesAfter;   // instr index -> homed VRegs it writes
    map<int, vector<VReg>> reloadsAfter;  // call index -> homed VRegs living across it
};

// Physical register lists (architecture-specific, passed in by caller)
struct PhysRegs {
    vector<string> intArgs;     // integer/pointer arg regs: "%rdi", "%rsi", ...
    vector<string> floatArgs;   // floating-point arg regs: "%xmm0", "%xmm1", ...
    vector<string> calleeSaved; // callee-saved regs: "%rbx", "%r12", ...
    vector<string> syscallArgs; // Linux raw syscall ABI arg regs (4th differs from intArgs: %r10, not %rcx)
    // Registers the x86 emitter uses as scratch (e.g. sign-extending an index,
    // shuffling call args) -- never assigned to a VReg, so a value placed here
    // by the allocator could be clobbered before its next use.
    vector<string> scratch;
    vector<string> floatAlloc;  // XMM regs assignable to float VRegs (none of floatArgs or the emitter's scratch)
    // The registers an instruction overwrites besides its destination.
    vector<string> (*clobbers)(const VInstr&);
    // Caller-saved integer regs a value may take when nothing in its live range
    // clobbers them; tried before calleeSaved, which costs a save and restore.
    vector<string> intAlloc = {};
};

// Live-range-based register allocator.
// A value keeps a register only if no instruction inside its live range
// clobbers it (PhysRegs::clobbers). Assigns each VReg to a physical register
// or stack slot:
//   - VRegs used only as one call's argument, with nothing clobbering that
//     argument register before → assigned directly to it.
//   - Other integer VRegs → phys.intAlloc where nothing clobbers it, else a
//     callee-saved register.
//   - When callee-saved registers are exhausted → spill to stack slot.
//   - Float VRegs → phys.floatAlloc when estimated cheaper than the stack
//     (a value living across a call is reloaded from its home slot after it).
//   - InitVar VRegs with no uses → stack slot (preserves the store side-effect).
//
// Returns RegAllocResult containing the RegMap and the required frame size.
RegAllocResult allocateRegisters(const VFunc& func, const PhysRegs& phys);
