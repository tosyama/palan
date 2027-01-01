/// Transforms of VProg: rewrites of a function between its generation and
/// register allocation.
///
/// @file PlnVTransform.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnTarget.h"
#include <map>
#include <set>

// release: also what only a release build does. floats: the program's float
// literals, whose values the rewrites may need.
void transformFunc(VFunc& func, const PlnTarget& target, bool release, const vector<VFloatLiteral>& floats);

// A frame block whose address does not escape gives a value stored to it to
// a later load of the same place and type in the same basic block, a constant
// also in those reached only from it; a block
// nothing loads from any more is not built at all.
// Two floats packed and stored there are read back as the halves.
void forwardFrameStores(VFunc& func);
// A loop over packs of small body goes over the whole ones in a copy, where
// their length is the constant 16; the loop as it was takes what is left.
void splitPackLoops(VFunc& func);
// A loop of small body that runs a small constant number of times is a copy of
// the body for each. Whether any was.
bool unrollLoops(VFunc& func);
// Integer variables one is copied to the other of, never live together with
// different values, become one: a parameter and a result of an expanded call,
// and the variable of the caller they come from and go to.
void mergeCopies(VFunc& func, const PlnTarget& target);
// A mask combined by '&&' with the opposite of another, which nothing else
// reads, takes the other's bits out of it.
void fuseMaskNots(VFunc& func);
// Where only the way on that found one reads the place a search of a whole
// pack's mask gives, the mask is tested first and the place taken there.
void deferMaskSearch(VFunc& func);
// An integer computed from constants alone is a constant, and a shift by a
// constant count shifts by an immediate, and an element at a constant index is
// at a constant offset: an expanded call's arguments bind
// its parameters to them. 0 - x is a negation, and a branch on a constant
// always goes one way.
void foldConstants(VFunc& func);

// A float multiplied by a constant 2.0 is added to itself: the same result,
// in fewer cycles.
void addForDoubling(VFunc& func, const vector<VFloatLiteral>& floats);
// An integer division or remainder by a constant is shifts for a power of
// two, else a multiplication by the divisor's scaled reciprocal and shifts.
void expandConstDivs(VFunc& func);
// A signed division or remainder of values known to be at least 0 is done
// unsigned, which gives the same result in fewer cycles.
void useUnsignedDivs(VFunc& func);
// A constant added to an element's index is in its displacement: a signed
// index narrower than 64 bits is taken not to leave its range.
void foldIndexOffsets(VFunc& func);
// In the loop of blocks first to last, an element whose index adds a value
// none of variant to one of them is at that value's element of a base made
// from it, which the loop then does not change. Whether any was. defCount
// and reads: how many times each VReg is defined and read, kept up to date;
// next: the first VReg not in use.
bool splitInvariantIndexes(VFunc& func, size_t first, size_t last, const std::set<VReg>& variant,
                           std::map<VReg, int>& defCount, std::map<VReg, int>& reads, VReg& next);
// The first VReg the function does not use.
VReg nextVReg(const VFunc& func);
// A way to a block that decides a conditional jump by values known on the way
// there (set in the block it comes from, or in those that one is reached only
// by falling from) goes straight to where the jump leads, making the updates
// of variables the block does first.
void threadJumps(VFunc& func);
// A copy, a packing of two floats, a setting to a constant or a computation
// other than a division whose value nothing reads on any path after it is
// dropped; a variable's initialization
// keeps the variable declared.
void removeDeadDefs(VFunc& func);

// A call to C's fabsf, fabs, sqrtf or sqrt becomes the target's instruction
// when it has one. C reserves these names for the standard library, whose
// functions they are.
void expandMathCalls(VFunc& func, const PlnTarget& target);

// A call to C's memcpy of a constant size up to the target's limit becomes
// loads and stores, the widest the target moves first.
void expandCopies(VFunc& func, const PlnTarget& target);
// A block no path reaches is dropped: what is left after a return, which would
// keep the code around it from the shapes later transforms look for.
void dropUnreachableBlocks(VFunc& func);
// An integer widened only to be compared with a constant the narrow type holds
// is compared narrow, without the extension.
void narrowCompares(VFunc& func);
// A computation a loop repeats with operands the loop does not change is done
// once before the loop; a division, which may trap, is not.
void hoistInvariants(VFunc& func);
// An element a loop stores each iteration and loads in the next is carried in
// a register, loaded once before the loop.
void carryStoredElements(VFunc& func);
// A computation repeated with the same operands is done once: in a block, or in
// one that is only reached from the block it was done in. Of the latter, not the
// widening of an integer.
void eliminateCommonExprs(VFunc& func);
// An int32 made only of constants at least 0, copies and sums of such is an
// index without widening: its register holds it zero-extended, and a sum is
// taken not to wrap.
void useNonNegIndexes(VFunc& func);
// A function whose entry branches to a return that calls nothing builds its
// frame on the other path, which reads its parameters from copies made there.
void deferFrame(VFunc& func);
// A comparison whose result only the conditional jump right after it reads
// becomes one compare-and-jump.
void fuseCmpJmps(VFunc& func);
// An if whose sides only move a value into one integer variable becomes a
// conditional move: a branch on data it cannot predict costs more than both
// sides' moves.
void selectMoves(VFunc& func);
// A jump to a block that only jumps goes where that one does; a conditional
// jump over such a block goes there itself with its condition negated; a jump
// to the block right after it is dropped.
void straightenJumps(VFunc& func);
// A jump to a loop's tail, a few instructions falling to the conditional jump
// back to the loop's head, is a copy of the tail and a jump to what follows it.
// Where an outer loop's head comes right after, the copy leaves the loop on the
// opposite condition and falls into the head.
void duplicateLoopTails(VFunc& func);
// An integer loaded, added to (or subtracted from, or a bit operation) and
// stored back to the same place, with nothing writing memory between, is
// updated there.
void fuseMemUpdates(VFunc& func);
// A load, a store or an address at a constant offset from an address that is
// itself a constant offset from a pointer is at the sum from that pointer,
// when both are defined once.
void foldAddrOffsets(VFunc& func);
// A frame block's address is computed again right before each instruction
// reading it, instead of being kept: in a register across calls it would be
// saved and reloaded, and a load or store can name the frame directly.
void rematFrameAddrs(VFunc& func);
