/// The target description: what register allocation knows of a target.
///
/// @file PlnTarget.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <vector>
#include "PlnVProg.h"

using std::vector;

// A physical register, numbered by its target; only the emitter knows its name.
using PhysReg = int;
constexpr PhysReg NoReg = -1;

struct PlnTarget {
    vector<PhysReg> intArgs;      // integer/pointer argument registers, in order
    vector<PhysReg> floatArgs;    // float argument registers, in order
    PhysReg         intRet;       // a single integer return value's register
    vector<PhysReg> calleeSaved;
    vector<PhysReg> syscallArgs;  // a raw system call's argument registers, in order
    // The emitter's scratch registers, never given to a value: one placed there
    // could be overwritten before its next use.
    vector<PhysReg> scratch;
    vector<PhysReg> floatAlloc;   // float registers a value may take
    // The registers an instruction overwrites besides its destination.
    vector<PhysReg> (*clobbers)(const VInstr&);
    // Caller-saved integer registers a value may take when nothing in its live
    // range clobbers them; tried before calleeSaved, which costs a save and restore.
    vector<PhysReg> intAlloc = {};
};
