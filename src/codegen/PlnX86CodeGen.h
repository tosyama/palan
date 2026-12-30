/// x86-64 AT&T assembly code generator.
///
/// @file PlnX86CodeGen.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <functional>
#include <map>
#include <set>
#include <ostream>
#include <sstream>
#include "PlnCodeGen.h"
#include "PlnRegAlloc.h"

// The allocator places a frame slot at an offset from where a frame pointer
// points, 8 below %rsp at entry; a function without one reaches the same
// address from %rsp, which it has moved down `reserved` bytes.
struct X86Frame {
    bool hasFramePointer = true;
    int reserved = 0;
    int redZone = 0;  // bytes of the frame below %rsp
    bool built = true;  // false on a path that returns before the frame is built
    bool pushed = false;  // the callee-saved registers are pushed, not stored in the frame's slots
    std::string slot(int offset) const
    {
        if (hasFramePointer) return std::to_string(offset) + "(%rbp)";
        return std::to_string(offset - 8 + reserved) + "(%rsp)";
    }
};

class PlnX86CodeGen : public PlnCodeGen {
    std::ostream& out;
    int codeAlign;
    bool release;
    bool sse42;  // the target's
    X86Frame frame;  // the function being emitted
    bool quickExitFrameless = false;  // its frame is built after the entry
    vector<int> blockOffsets;  // its frame blocks' frame-base offsets
    // Code reached only rarely, placed after the function's own.
    std::ostringstream cold;
    int coldLabels = 0;
    bool absMask[2] = {false, false};  // flo32's, flo64's

    bool signBits[2] = {};    // whether some instruction reads .LCsign32, .LCsign64
    bool firstBytes = false;  // whether some instruction reads .LCfirst
    std::set<int> byteSplats;  // the bytes repeated 16 times some instruction reads
    std::map<vector<ByteRange>, string> rangeLabels;  // the constants pcmpestri reads

    string srcOperand(const PhysLoc& loc) const;
    string indexedAddr(const PhysLoc& base, const PhysLoc& idx, int scale, int offset);

    // Low-level emit helpers
    void emitSection(const string& name);
    // A section of its own for one symbol, so the linker drops it when nothing refers to it.
    void emitSectionOf(const string& kind, const string& label);
    void emitGlobal(const string& name);
    void emitLabel(const string& name);
    void emitStringLiteral(const string& label, const string& value);
    void emitStaticData(const StaticBlock& b);
    void emitNoteGnuStack();
    void emitLeaLabel(const string& reg, const string& label);
    void emitMovImm(const string& dst, bool dst_is_mem, VRegType type, long long value);
    void emitConvert(const string& dstBase, const PhysLoc& src, VRegType from, VRegType to);
    void emitX87Convert(const Convert& c, const RegMap& rm);
    void emitX87RetStore(VReg dst, const RegMap& rm);
    void emitCallC(const string& name, int nFloatArgs, bool indirect);
    int  emitCallArgs(const vector<VReg>& args, const RegMap& rm, int& nFloatArgs,
                      const PhysLoc* callee = nullptr, const vector<StructArgSpan>& structArgs = {});

    // Per-function prologue
    void emitFuncPrologue(const VFunc& func, const RegAllocResult& ra);
    void emitFrameBuild(const RegAllocResult& ra);
    void emitHomeMove(VReg v, const RegMap& rm, bool store);
    void emitRetMoves(const vector<VReg>& dsts, const vector<VRegType>& types,
                      const vector<PhysReg>& regs, const RegMap& rm);
    void emitInstrParamIn(const ParamIn& i, const RegMap& rm);

    // Shared helper: emit a binary reg-reg arithmetic instruction (Add/Sub/Mul/BitAnd/BitOr/BitXor)
    void emitBinArith(const string& op, VReg dst, VReg lhs, VReg rhs, VRegType type, const RegMap& rm);
    void emitIntDivMod(VReg dst, VReg lhs, VReg rhs, VRegType type, const char* result_reg, const RegMap& rm);
    // Shared helper: emit a unary reg arithmetic instruction (Neg's integer path/BitNot)
    void emitUnArith(const string& op, VReg dst, VReg src, VRegType type, const RegMap& rm);

    // Per-instruction emit helpers
    void emitInstrLeaLabel(const LeaLabel& i, const RegMap& rm);
    void emitInstrLoadGotAddr(const LoadGotAddr& i, const RegMap& rm);
    void emitInstrMovImm(const MovImm& i, const RegMap& rm);
    void emitInstrInitVar(const InitVar& i, const RegMap& rm);
    void emitInstrInitVarF(const InitVarF& i, const RegMap& rm);
    void emitInstrMul(const Mul& i, const RegMap& rm);
    void emitInstrAdd(const Add& i, const RegMap& rm);
    void emitInstrDerefUpdate(const DerefUpdate& i, const RegMap& rm);
    bool emitLea(VReg dst, VReg base, VReg index, int scale, long long disp, VRegType type, const RegMap& rm);
    void emitInstrMulHigh(const MulHigh& i, const RegMap& rm);
    void emitInstrDiv(const Div& i, const RegMap& rm);
    void emitInstrMod(const Mod& i, const RegMap& rm);
    void emitInstrNeg(const Neg& i, const RegMap& rm);
    void emitInstrBitNot(const BitNot& i, const RegMap& rm);
    void emitInstrShift(const Shift& i, const RegMap& rm);
    void emitInstrShiftImm(const ShiftImm& i, const RegMap& rm);
    void emitInstrPackF32x2(const PackF32x2& i, const RegMap& rm);
    void emitInstrPackLoad(const PackLoad& i, const RegMap& rm);
    void emitInstrAbs(const Abs& i, const RegMap& rm);
    void emitInstrSqrt(const Sqrt& i, const RegMap& rm);
    void emitPackLogic(const string& op, VReg dst, VReg lhs, VReg rhs, const RegMap& rm);
    string packReg(VReg v, const char* scratch, const RegMap& rm);
    void emitInstrSplat(const Splat& i, const RegMap& rm);
    void emitInstrPackArith(const PackArith& i, const RegMap& rm);
    void emitInstrPackKeep(const PackKeep& i, const RegMap& rm);
    void emitInstrPackSelect(const PackSelect& i, const RegMap& rm);
    void emitInstrMaskBits(const MaskBits& i, const RegMap& rm);
    void emitInstrLowestBit(const LowestBit& i, const RegMap& rm);
    void emitInstrPackStore(const PackStore& i, const RegMap& rm);
    void emitInstrPackSum(const PackSum& i, const RegMap& rm);
    void emitOnPackCopies(VReg dst, VReg lhs, VReg rhs, const RegMap& rm, const std::function<void(const string&)>& ops);
    void emitInstrPackCmp(const PackCmp& i, const RegMap& rm);
    void emitByteCmp(VReg dst, VReg src, const string& with, PackCmpOp op, const RegMap& rm);
    void emitFirstSet(const string& mask, VReg dst, VReg len, int size, const RegMap& rm);
    string byteSplat(int byte);
    void emitPcmpestri(const FindInRanges& f, const RegMap& rm);
    void emitInstrFindInRanges(const FindInRanges& i, const RegMap& rm);
    void emitInstrCmp(const Cmp& i, const RegMap& rm);
    void emitInstrCmpJmp(const CmpJmp& i, const RegMap& rm);
    void emitInstrCMov(const CMov& i, const RegMap& rm);
    string emitCompare(const string& op, VReg lhs, VReg rhs, VRegType type, const RegMap& rm, bool test = false);
    void emitInstrConvert(const Convert& i, const RegMap& rm);
    void emitInstrCallC(const CallC& i, const RegMap& rm);
    void emitInstrCallPln(const CallPln& i, const RegMap& rm);
    void emitInstrCallSys(const CallSys& i, const RegMap& rm);
    void emitInstrRetPln(const RetPln& i, const RegMap& rm, const RegAllocResult& ra);
    void emitInstrCondJmp(const CondJmp& i, const RegMap& rm);
    void emitInstrMov(const Mov& i, const RegMap& rm);
    void emitInstrDerefLoadIdx(const DerefLoadIdx& dl, const RegMap& rm);
    void emitInstrDerefStoreIdx(const DerefStoreIdx& ds, const RegMap& rm);
    void emitInstrCalcAddrIdx(const CalcAddrIdx& ca, const RegMap& rm);
    void emitInstrDerefLoad (const DerefLoad&  dl, const RegMap& rm);
    void emitInstrDerefStore(const DerefStore& ds, const RegMap& rm);
    void emitInstrCalcAddr  (const CalcAddr&   ca, const RegMap& rm);
    void emitInstrLeaLocal  (const LeaLocal&   ll, const RegMap& rm);
    void emitInstrFrameAddr (const FrameAddr&  fa, const RegMap& rm);
    string derefAddr(const PhysLoc& ptr, int offset);

public:

    explicit PlnX86CodeGen(std::ostream& out, int codeAlign = 16, bool release = false, bool sse42 = false)
        : out(out), codeAlign(codeAlign), release(release), sse42(sse42) {}

    void emit(const VProg& prog, const vector<RegAllocResult>& allocs) override;
    // The program entry: a _start that calls mainSymbol(argc, argv), then exit(0).
    void emitEntry(const vector<string>& symbols);
};
