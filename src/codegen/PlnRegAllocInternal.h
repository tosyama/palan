/// Shared by the register allocator's parts.
///
/// @file PlnRegAllocInternal.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnRegAlloc.h"
#include <functional>

struct VRegMeta {
    VRegType type         = VRegType::Int64;
    int      def_idx      = -1;
    int      first_def    = -1;
    bool     isVar        = false;   // true if a declared variable (InitVar/InitVarF/DeclVar)
    bool     addrTaken    = false;
    vector<int> writes;              // instructions writing it (defs and Mov into it)
    vector<int> accesses;            // every operand occurrence, writes included
    int      last_any_use = -1;      // last use by non-call-argument instructions
    vector<int> call_uses;           // calls taking it in an argument register
    bool     isRetValue   = false;   // true if used by RetPln
    int      live_end     = -1;      // last instruction the value must survive to
};

// Moves to insert: at a block's start, and before the jump ending it.
struct BlockMoves {
    map<int, vector<Mov>> atStart, atEnd;
};

// The operands a two-address instruction's result may share a register
// with where they die there: the left one, and the right one if they commute.
std::pair<VReg, vector<VReg>> sharedOperands(const VInstr& instr);

// An integer on the stack that a loop uses is kept in one of regs that nothing
// holds or overwrites over the loop: loaded before it, and stored where the
// loop is left if it writes the value and the value is live there. A written
// value is left alone when a block it is live into is also reached from
// outside the loop, as there is no place for the store.
// loops: each header and the blocks of its loop.
void reloadBeforeLoops(VFunc& func, const PlnTarget& target, const vector<PhysReg>& regs,
                       const map<int, vector<char>>& loops, map<VReg, VRegMeta>& meta, RegMap& result,
                       const std::function<bool(int block, VReg)>& liveInto, BlockMoves& moves);
