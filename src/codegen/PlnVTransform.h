/// Transforms of VProg: rewrites of a function between its generation and
/// register allocation.
///
/// @file PlnVTransform.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnVProg.h"

void transformFunc(VFunc& func);

// A frame block whose address does not escape gives a value stored to it to
// a later load of the same place and type in the same basic block; a block
// nothing loads from any more is not built at all.
void forwardFrameStores(VFunc& func);
