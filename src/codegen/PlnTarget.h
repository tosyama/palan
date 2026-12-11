/// The target description: what register allocation knows of a target.
///
/// @file PlnTarget.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <vector>
#include "PlnVProg.h"

using std::vector;

struct PlnTarget {
    vector<PhysReg> intArgs;      // integer/pointer argument registers, in order
    vector<PhysReg> floatArgs;    // float argument registers, in order
    vector<PhysReg> calleeSaved;
    vector<PhysReg> syscallArgs;  // a raw system call's argument registers, in order
    // The emitter's scratch registers, never given to a value: one placed there
    // could be overwritten before its next use.
    vector<PhysReg> scratch;
    vector<PhysReg> floatAlloc;   // float registers a value may take
    // The registers a call's values come back in, in order; NoReg for one the
    // register file does not hold. sysv: a struct's eightbytes.
    vector<PhysReg> (*retRegs)(const vector<VRegType>& types, bool sysv);
    // The registers an instruction overwrites besides its destination.
    vector<PhysReg> (*clobbers)(const VInstr&);
    // Caller-saved integer registers a value may take when nothing in its live
    // range clobbers them; tried before calleeSaved, which costs a save and restore.
    vector<PhysReg> intAlloc = {};
    // Float registers a value may take when nothing in its live range clobbers them.
    vector<PhysReg> floatCallerAlloc = {};
    // Whether the target has an instruction for a float's absolute value, and
    // for its square root.
    bool floatAbs = false;
    bool floatSqrt = false;
};
