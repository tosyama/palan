/// Helpers the transforms of VProg share.
///
/// @file PlnVTransformInternal.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnVTransform.h"
#include <functional>
#include <map>
#include <set>

// An integer, a pointer included.
inline bool isIntType(VRegType t)
{
    return !isFloat(t) && !isX87(t) && t != VRegType::Vec128;
}
// Renames every VReg an instruction names, and every label it jumps to.
void renameInstr(VInstr& instr, const std::function<VReg(VReg)>& reg,
                 const std::function<std::string(const std::string&)>& label);
// An integer computed on 64 bits, as a value of type t: wrapped and extended.
long long wrapTo(unsigned long long v, VRegType t);
// Whether (a op b) holds, for values as wrapTo gives them.
bool compared(const std::string& op, unsigned long long a, unsigned long long b, bool isSigned);
// How many instructions define each VReg.
std::map<VReg, int> defCounts(const VFunc& func);
// The locals whose address is taken, read and written through the address too.
std::set<VReg> addrTakenLocals(const VFunc& func);
