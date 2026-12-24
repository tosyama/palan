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
// whose stackOffset is relative to the frame base (e.g. -8): where a frame
// pointer points, 8 below %rsp at entry, whether or not the function has one.
struct PhysLoc {
    PhysReg  reg;
    VRegType type;
    int      stackOffset = 0;  // valid when reg is NoReg
    // A float value kept in a (caller-saved) XMM register across a call is
    // also stored here after each write, and reloaded from here after each call.
    int      homeOffset = 0;   // 0: no home slot
    // A loaded value read only by the next instruction stays where it was
    // loaded from, offset(base, index, scale), and that instruction reads it there.
    PhysReg  memBase  = NoReg;
    PhysReg  memIndex = NoReg;
    int      memScale = 1;
    int      memOffset = 0;
    // A constant every reader takes in place: an integer immediate, or a float at its label.
    bool      isImm = false;
    long long imm = 0;
    string    memLabel;
    // A frame block's address its readers, loads and stores, name directly.
    int       frameBlock = -1;
    // Not in a register: a stack slot, or where its readers take it in place.
    bool isStack() const { return reg == NoReg; }
    bool isLoadedFrom() const { return memBase != NoReg; }
    bool inPlace() const { return isImm || isLoadedFrom() || !memLabel.empty() || frameBlock >= 0; }
};

using RegMap = map<VReg, PhysLoc>;

struct RegAllocResult {
    RegMap regMap;
    int    frameSize;          // bytes to reserve on stack (0 if no spills/callee-saves needed)
    vector<PhysReg>   usedCalleeSaved;  // callee-saved regs used, in allocation order
    vector<int>       frameBlockOffsets;  // frame-base offset of each VFunc::frameBlocks entry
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
// The moves its placements need (a parameter's off its argument register,
// a homed float's store and reload) are inserted into func's blocks.
// release: also keeps what a loop reads from the stack in registers left free.
RegAllocResult allocateRegisters(VFunc& func, const PlnTarget& target, bool release = false);
