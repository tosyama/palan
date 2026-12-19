/// Helpers the transforms of VProg share.
///
/// @file PlnVTransformInternal.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnVTransform.h"
#include <map>
#include <set>

// An integer, a pointer included.
inline bool isIntType(VRegType t)
{
    return !isFloat(t) && !isX87(t) && t != VRegType::Vec128;
}
// How many instructions define each VReg.
std::map<VReg, int> defCounts(const VFunc& func);
// The locals whose address is taken, read and written through the address too.
std::set<VReg> addrTakenLocals(const VFunc& func);
