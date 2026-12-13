/// Transforms of VProg: rewrites of a function between its generation and
/// register allocation.
///
/// @file PlnVTransform.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnTarget.h"

void transformFunc(VFunc& func, const PlnTarget& target);

// A frame block whose address does not escape gives a value stored to it to
// a later load of the same place and type in the same basic block; a block
// nothing loads from any more is not built at all.
// Two floats packed and stored there are read back as the halves.
void forwardFrameStores(VFunc& func);
// A copy or a packing of two floats whose result nothing reads is dropped.
void removeDeadDefs(VFunc& func);

// A call to C's fabsf, fabs, sqrtf or sqrt becomes the target's instruction
// when it has one. C reserves these names for the standard library, whose
// functions they are.
void expandMathCalls(VFunc& func, const PlnTarget& target);

// A call to C's memcpy of a constant size up to the target's limit becomes
// loads and stores, the widest the target moves first.
void expandCopies(VFunc& func, const PlnTarget& target);
// A comparison whose result only the conditional jump right after it reads
// becomes one compare-and-jump.
void fuseCmpJmps(VFunc& func);
// A load, a store or an address at a constant offset from an address that is
// itself a constant offset from a pointer is at the sum from that pointer,
// when both are defined once.
void foldAddrOffsets(VFunc& func);
// A frame block's address is computed again right before each instruction
// reading it, instead of being kept: in a register across calls it would be
// saved and reloaded, and a load or store can name the frame directly.
void rematFrameAddrs(VFunc& func);
