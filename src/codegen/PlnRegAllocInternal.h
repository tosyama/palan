/// Shared by the register allocator's parts.
///
/// @file PlnRegAllocInternal.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnRegAlloc.h"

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

// An integer on the stack that a loop reads and never writes is
// loaded once before the loop, into one of regs that nothing holds or
// overwrites from there to the loop's end; the loop reads it there. The loads,
// to go before the jump ending a block, are left in atBlockEnd.
// loops: each header and the blocks of its loop.
void reloadBeforeLoops(VFunc& func, const PlnTarget& target, const vector<PhysReg>& regs,
                       const map<int, vector<char>>& loops, map<VReg, VRegMeta>& meta, RegMap& result,
                       map<int, vector<VInstr>>& atBlockEnd);
