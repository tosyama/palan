/// Virtual register allocator.
///
/// @file PlnRegAlloc.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <map>
#include <string>
#include <vector>
#include "PlnTarget.h"

using std::map;
using std::string;
using std::vector;

// Physical register location: either a physical register or a stack slot,
// whose stackOffset is the frame-pointer-relative offset (e.g. -8).
struct PhysLoc {
    PhysReg  reg;
    VRegType type;
    int      stackOffset = 0;  // valid when reg is NoReg
    // A float value kept in a (caller-saved) XMM register across a call is
    // also stored here after each write, and reloaded from here after each call.
    int      homeOffset = 0;   // 0: no home slot
    bool isStack() const { return reg == NoReg; }
};

using RegMap = map<VReg, PhysLoc>;

struct RegAllocResult {
    // Parameter remapped from its argument register to a callee-saved register or stack slot.
    // X86CodeGen emits a move from srcArgReg to dst at function entry.
    struct ParamCopy {
        PhysReg  srcArgReg;
        PhysLoc  dst;
        VRegType type;
    };

    RegMap regMap;
    int    frameSize;          // bytes to reserve on stack (0 if no spills/callee-saves needed)
    vector<PhysReg>   usedCalleeSaved;  // callee-saved regs used, in allocation order
    vector<ParamCopy> paramCopies;      // params moved from arg regs due to call-crossing
    vector<int>       frameBlockOffsets;  // %rbp offset of each VFunc::frameBlocks entry
    map<int, vector<VReg>> storesAfter;   // instr index -> homed VRegs it writes
    map<int, vector<VReg>> reloadsAfter;  // call index -> homed VRegs living across it
};

// Live-range-based register allocator.
// A value keeps a register only if no instruction inside its live range
// clobbers it (PlnTarget::clobbers). Assigns each VReg to a physical register
// or stack slot:
//   - VRegs used only as one call's argument, with nothing clobbering that
//     argument register before → assigned directly to it.
//   - Other integer VRegs → target.intAlloc where nothing clobbers it, else a
//     callee-saved register.
//   - When callee-saved registers are exhausted → spill to stack slot.
//   - Float VRegs → target.floatAlloc when estimated cheaper than the stack
//     (a value living across a call is reloaded from its home slot after it).
//   - InitVar VRegs with no uses → stack slot (preserves the store side-effect).
//
// Returns RegAllocResult containing the RegMap and the required frame size.
RegAllocResult allocateRegisters(const VFunc& func, const PlnTarget& target);
