/// Virtual instruction set (IR) for palan-codegen.
///
/// @file PlnVProg.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <string>
#include <vector>
#include <variant>
#include <utility>
#include <optional>
#include <map>

using std::string;
using std::vector;

using VReg = int;
// A physical register, numbered by its target; only the emitter knows its name.
using PhysReg = int;
constexpr PhysReg NoReg = -1;

// Data size / type of a virtual register value
enum class VRegType {
    Ptr64,    // pointer (64-bit)
    Int8,
    Int16,
    Int32,
    Int64,
    Uint8,
    Uint16,
    Uint32,
    Uint64,
    Float32,
    Float64,
    Float80,  // x87 extended precision in a 16-byte stack slot, never in a register
    Vec128,   // 16 bytes taken as a whole
};

// An SSE float, which travels in an XMM register.
inline bool isFloat(VRegType t) {
    return t == VRegType::Float32 || t == VRegType::Float64;
}

// A value that travels in an XMM register.
inline bool inXmm(VRegType t) { return isFloat(t) || t == VRegType::Vec128; }

inline bool isX87(VRegType t) { return t == VRegType::Float80; }

inline int intWidth(VRegType t) {
    switch (t) {
        case VRegType::Int8:  case VRegType::Uint8:  return 1;
        case VRegType::Int16: case VRegType::Uint16: return 2;
        case VRegType::Int32: case VRegType::Uint32: return 4;
        default:                                     return 8;  // Int64, Uint64, Ptr64
    }
}

inline int sizeOf(VRegType t)
{
    if (t == VRegType::Float32) return 4;
    if (t == VRegType::Float64) return 8;
    if (t == VRegType::Float80 || t == VRegType::Vec128) return 16;
    return intWidth(t);
}

inline bool isSignedInt(VRegType t) {
    switch (t) {
        case VRegType::Int8: case VRegType::Int16: case VRegType::Int32: case VRegType::Int64:
            return true;
        default:
            return false;
    }
}

// -------- Virtual instructions --------

struct LeaLabel  { VReg dst; VRegType type; string label; };       // dst = address of label
struct LoadGotAddr { VReg dst; string label; };                   // dst = address of a shared library's function, read from the GOT
struct MovImm    { VReg dst; VRegType type; long long value; };    // dst = immediate integer
struct InitVar   { VReg dst; VRegType type; long long imm; };      // variable init: dst_vreg = imm
struct InitVarF  { VReg dst; VRegType type; string label; };       // variable init: dst_vreg = float at label
struct DeclVar   { VReg dst; VRegType type; };                     // variable decl without initializer (no code)
struct Add      { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs + rhs
struct Sub      { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs - rhs
struct Mul      { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs * rhs
struct MulHigh  { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = the high 64 bits of lhs * rhs, type Int64 or Uint64
struct Div      { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs / rhs
struct Mod      { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs % rhs
struct Neg      { VReg dst; VReg src; VRegType type; };            // dst = -src
struct BitAnd   { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs & rhs
struct BitOr    { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs | rhs
struct BitXor   { VReg dst; VReg lhs; VReg rhs; VRegType type; }; // dst = lhs ^ rhs
struct BitNot   { VReg dst; VReg src; VRegType type; };            // dst = ~src
enum class ShiftOp { Shl, Shr, Sar, Rol, Ror };  // Sar only lowers division and signed bit-fields; Palan has no arithmetic shift
struct Shift    { VReg dst; VReg lhs; VReg rhs; ShiftOp op; VRegType type; }; // count taken modulo the width
struct ShiftImm { VReg dst; VReg src; int count; ShiftOp op; VRegType type; }; // 0 < count < width
struct PackF32x2 { VReg dst; VReg lo; VReg hi; };                               // Float64 dst = lo, hi as its two halves
// A float's absolute value and square root, for a target with instructions for
// them. fallback: the C function a square root that is NaN is taken again from,
// so errno is set as the call would set it. saved: the registers holding a
// value past the instruction that a call may overwrite, which register
// allocation fills in.
struct Abs  { VReg dst; VReg src; VRegType type; };
struct Sqrt { VReg dst; VReg src; VRegType type; string fallback; vector<PhysReg> saved = {}; };
// The pack of the elements of size bytes from base + idx * size on: 16 / size, or
// the first len when that is less, with none past them read; the rest of dst is
// then unspecified. A len of -1, here and in the searches of a pack, is all.
struct PackLoad { VReg dst; VReg base; VReg idx; VReg len; int size = 1; };
// Those elements in memory = src's; no byte past them is written.
struct PackStore { VReg base; VReg idx; VReg src; VReg len; int size = 1; };
// The index in the pack src, whose first len bytes are its elements, of the
// first one in one of the ranges (both ends included), or len.
struct ByteRange { int lo, hi; auto operator<=>(const ByteRange&) const = default; };
struct FindInRanges { VReg dst; VReg src; VReg len; vector<ByteRange> ranges; };
// Every element of dst, of the type, is src.
struct Splat { VReg dst; VReg src; VRegType type = VRegType::Uint8; };
// Each element of lhs with rhs's; type: the elements'. Mul is of 32-bit integers and floats, Div of floats.
enum class PackOp { Add, Sub, Mul, Div };
struct PackArith { VReg dst; VReg lhs; VReg rhs; PackOp op; VRegType type; };
// The first len elements, of size bytes, of lhs and the others of rhs.
struct PackKeep { VReg dst; VReg lhs; VReg rhs; VReg len; int size; };
// The elements of lhs where the mask is set, and those of rhs elsewhere.
struct PackSelect { VReg dst; VReg mask; VReg lhs; VReg rhs; };
// The bits of rhs that lhs does not have: a mask with the opposite of another.
struct PackAndNot { VReg dst; VReg lhs; VReg rhs; };
// The sum of all elements of src, whose type is type, added in sumType.
struct PackSum { VReg dst; VReg src; VRegType type; VRegType sumType; };
// A mask, every bit of an element set where the comparison of lhs's with rhs's, or
// of a byte with imm, holds; and, or and not on Vec128 combine them. Bytes are
// compared by Eq, Le and Ge, other integers by Eq and Gt, floats by Eq, Ne, Lt and Le.
enum class PackCmpOp { Eq, Ne, Lt, Le, Gt, Ge };
struct PackCmp    { VReg dst; VReg lhs; VReg rhs; PackCmpOp op; VRegType type = VRegType::Uint8; };
struct PackCmpImm { VReg dst; VReg src; int imm; PackCmpOp op; };
// The index of the first element, of size bytes, set in the mask src, which has len of them, or len.
struct FindFirst  { VReg dst; VReg src; VReg len; int size = 1; };
// A uint32 with a bit for each of the first len elements, of size bytes, of the mask src: set for a yes.
struct MaskBits   { VReg dst; VReg src; VReg len; int size = 1; };
// The position, an int64, of the lowest bit set in a uint32 that is not 0.
struct LowestBit  { VReg dst; VReg src; };
struct Cmp      { VReg dst; string op; VReg lhs; VReg rhs; VRegType type; }; // dst (uint8) = (lhs op rhs) ? 1 : 0
struct Convert  { VReg dst; VReg src; VRegType from; VRegType to; }; // dst = (to)src
// dsts/retTypes hold zero (statement-level, no return used), one (an ordinary
// scalar/pointer return), or more (a struct-by-value return classified into
// eightbytes by palan-sa; each dst receives one eightbyte from its return
// register, then a DerefStore writes it into the destination struct) VRegs
// -- the same shape as CallPln, so both share PlnRegAlloc's CallPln visitor
// logic.
// With callee set, the call goes through that function pointer instead of
// name: a call through a pointer always uses the C convention.
// structArgs marks the runs of args that are the eightbytes of one struct
// passed by value (in argument order).
struct StructArgSpan { size_t first; size_t count; bool inMemory; int align = 8; };
// variadic: the callee takes `...`, so %al carries the count of float
// arguments in registers.
struct CallC    { string name; vector<VReg> args; vector<VReg> dsts; vector<VRegType> retTypes;
                  std::optional<VReg> callee = std::nullopt; vector<StructArgSpan> structArgs = {};
                  bool variadic = false; };
// sysvRet: the dsts are a returned struct's eightbytes, in the System V
// return registers instead of Palan's multiple-value ones.
struct CallPln  { string name; vector<VReg> args; vector<VReg> dsts; vector<VRegType> retTypes; bool sysvRet = false; };
// Same dsts/retTypes shape as CallC/CallPln, but always 0 or 1 (palan-sa's
// validateSyscallDecl rejects multi-return syscall declarations) and no
// name -- num is the Linux syscall number (raw syscall ABI, not System V).
struct CallSys  { long long num; vector<VReg> args; vector<VReg> dsts; vector<VRegType> retTypes; };
struct RetPln   { vector<VReg> rets; vector<VRegType> types; bool sysvRet = false; };
struct BlockEnter {};
struct BlockLeave { vector<VReg> expiredVars; };
struct Jmp        { string label; };                             // jmp label
struct CondJmp    { string label; VReg cond; bool jumpIfZero; }; // testl+je/jne
// Jumps to label when (lhs op rhs) is false with jumpIfFalse, else when it is true;
// with test, op is == or != and compares lhs & rhs with 0.
struct CmpJmp     { string label; string op; VReg lhs; VReg rhs; VRegType type; bool jumpIfFalse; bool test = false; };
// Jumps to label when no byte is set in the mask src of a whole pack.
struct MaskJmp    { string label; VReg src; };
// A range a value lies in, both ends included.
struct VRange { __int128 lo, hi; };
// dst = src (variable update); range: what src is known to lie in.
struct Mov        { VReg dst; VReg src; VRegType type; std::optional<VRange> range = std::nullopt; };
// dst = src when (lhs op rhs), an integer comparison; dst keeps its value otherwise.
struct CMov       { VReg dst; VReg src; string op; VReg lhs; VReg rhs; VRegType cmpType; VRegType type; };
struct Copy       { VReg dst; VReg src; VRegType type; };        // dst = src (defines dst)
// Moves register allocation adds: a float value kept in a register across a
// call between its register and its home slot, and a parameter off its
// argument register at entry (to its home slot with toHome).
struct SaveHome   { VReg v; };
struct LoadHome   { VReg v; };
struct ParamIn    { PhysReg src; VReg dst; VRegType type; bool toHome = false; };
// The index of these is 64 bits wide, or a uint32 or an int32 at least 0, which
// a register holds zero-extended (the target keeps it so where a value comes from C).
struct DerefLoadIdx  { VReg dst; VReg base; VReg idx; int scale; int offset; VRegType type; };  // dst = *(base + idx*scale + offset)
struct DerefStoreIdx { VReg base; VReg idx; int scale; int offset; VReg src; VRegType type; };  // *(base + idx*scale + offset) = src
struct CalcAddrIdx   { VReg dst; VReg base; VReg idx; int scale; int offset; };                  // dst = base + idx*scale + offset (no dereference)
struct DerefLoad     { VReg dst; VReg ptr; int offset; VRegType type; };                               // dst = *(ptr+offset)
struct DerefStore    { VReg ptr; int offset; VReg src;  VRegType type; };                              // *(ptr+offset) = src
struct CalcAddr      { VReg dst; VReg ptr; int offset; };                                              // dst = ptr + offset (no dereference)
struct LeaLocal      { VReg dst; VReg local; };                                                        // dst = &local (local's own stack slot address)
struct FrameAddr     { VReg dst; int block; };                                                         // dst = address of VFunc::frameBlocks[block]
// *(ptr + idx*scale + offset) op= src, an integer; idx is -1 for none.
enum class UpdateOp { Add, Sub, And, Or, Xor };
struct DerefUpdate   { VReg ptr; VReg idx; int scale; int offset; VReg src; UpdateOp op; VRegType type; };

using VInstr = std::variant<LeaLabel, LoadGotAddr, MovImm, InitVar, InitVarF, DeclVar, Add, Sub, Mul, MulHigh, Div, Mod, Neg,
                             BitAnd, BitOr, BitXor, BitNot, Shift, ShiftImm, PackF32x2, Abs, Sqrt, PackLoad, PackStore, FindInRanges, Splat, PackArith, PackKeep, PackSelect, PackAndNot, PackSum, PackCmp, PackCmpImm, FindFirst, MaskBits, LowestBit, Cmp, Convert,
                             CallC, CallPln, CallSys, RetPln,
                             BlockEnter, BlockLeave,
                             Jmp, CondJmp, CmpJmp, MaskJmp, Mov, CMov, Copy, DerefLoadIdx, DerefStoreIdx, CalcAddrIdx,
                             DerefLoad, DerefStore, CalcAddr, LeaLocal, FrameAddr, DerefUpdate,
                             SaveHome, LoadHome, ParamIn>;

// The VRegs an instruction reads, and those it writes with their types. Mov
// writes its variable, which it does not define; LeaLocal reads the local whose
// address it takes. The moves the register allocator inserts are not listed:
// no pass before it sees them.
struct VOperands {
    std::vector<VReg> reads;
    std::vector<std::pair<VReg, VRegType>> writes;
};

inline VOperands operandsOf(const VInstr& instr)
{
    using O = VOperands;
    auto bin = [](VReg dst, VReg lhs, VReg rhs, VRegType t) { return O{{lhs, rhs}, {{dst, t}}}; }; // LCOV_EXCL_BR_LINE
    auto un = [](VReg dst, VReg src, VRegType t) { return O{{src}, {{dst, t}}}; }; // LCOV_EXCL_BR_LINE
    auto def = [](VReg dst, VRegType t) { return O{{}, {{dst, t}}}; }; // LCOV_EXCL_BR_LINE
    auto call = [](std::optional<VReg> callee, const std::vector<VReg>& args,
                   const std::vector<VReg>& dsts, const std::vector<VRegType>& types) {
        O o;
        if (callee) o.reads.push_back(*callee);
        o.reads.insert(o.reads.end(), args.begin(), args.end());
        for (size_t k = 0; k < dsts.size(); k++) o.writes.push_back({dsts[k], types[k]});
        return o;
    };
    if (auto* i = std::get_if<LeaLabel>(&instr))    return def(i->dst, i->type);
    if (auto* i = std::get_if<LoadGotAddr>(&instr)) return def(i->dst, VRegType::Ptr64);
    if (auto* i = std::get_if<MovImm>(&instr))      return def(i->dst, i->type);
    if (auto* i = std::get_if<InitVar>(&instr))     return def(i->dst, i->type);
    if (auto* i = std::get_if<InitVarF>(&instr))    return def(i->dst, i->type);
    if (auto* i = std::get_if<DeclVar>(&instr))     return def(i->dst, i->type);
    if (auto* i = std::get_if<Add>(&instr))         return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<Sub>(&instr))         return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<Mul>(&instr))         return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<MulHigh>(&instr))     return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<Div>(&instr))         return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<Mod>(&instr))         return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<Neg>(&instr))         return un(i->dst, i->src, i->type);
    if (auto* i = std::get_if<BitAnd>(&instr))      return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<BitOr>(&instr))       return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<BitXor>(&instr))      return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<BitNot>(&instr))      return un(i->dst, i->src, i->type);
    if (auto* i = std::get_if<Shift>(&instr))       return bin(i->dst, i->lhs, i->rhs, i->type);
    if (auto* i = std::get_if<ShiftImm>(&instr))    return un(i->dst, i->src, i->type);
    if (auto* i = std::get_if<PackF32x2>(&instr))   return bin(i->dst, i->lo, i->hi, VRegType::Float64);
    if (auto* i = std::get_if<Abs>(&instr))         return un(i->dst, i->src, i->type);
    if (auto* i = std::get_if<Sqrt>(&instr))        return un(i->dst, i->src, i->type);
    // A whole pack's len, -1, is no VReg.
    auto packLen = [](O o, VReg len) { if (len >= 0) o.reads.push_back(len); return o; }; // LCOV_EXCL_BR_LINE
    if (auto* i = std::get_if<FindInRanges>(&instr)) return packLen(un(i->dst, i->src, VRegType::Int64), i->len);
    if (auto* i = std::get_if<Splat>(&instr))       return un(i->dst, i->src, VRegType::Vec128);
    if (auto* i = std::get_if<PackArith>(&instr))   return bin(i->dst, i->lhs, i->rhs, VRegType::Vec128);
    if (auto* i = std::get_if<PackKeep>(&instr))    return packLen(bin(i->dst, i->lhs, i->rhs, VRegType::Vec128), i->len);
    if (auto* i = std::get_if<PackAndNot>(&instr))  return bin(i->dst, i->lhs, i->rhs, VRegType::Vec128);
    if (auto* i = std::get_if<PackSelect>(&instr))  return O{{i->mask, i->lhs, i->rhs}, {{i->dst, VRegType::Vec128}}};
    if (auto* i = std::get_if<PackSum>(&instr))     return un(i->dst, i->src, i->sumType);
    if (auto* i = std::get_if<PackCmp>(&instr))     return bin(i->dst, i->lhs, i->rhs, VRegType::Vec128);
    if (auto* i = std::get_if<PackCmpImm>(&instr))  return un(i->dst, i->src, VRegType::Vec128);
    if (auto* i = std::get_if<FindFirst>(&instr))   return packLen(un(i->dst, i->src, VRegType::Int64), i->len);
    if (auto* i = std::get_if<MaskBits>(&instr))    return packLen(un(i->dst, i->src, VRegType::Uint32), i->len);
    if (auto* i = std::get_if<LowestBit>(&instr))   return un(i->dst, i->src, VRegType::Int64);
    if (auto* i = std::get_if<PackLoad>(&instr))    return packLen(bin(i->dst, i->base, i->idx, VRegType::Vec128), i->len);
    if (auto* i = std::get_if<PackStore>(&instr))   return packLen(O{{i->base, i->idx, i->src}, {}}, i->len);
    if (auto* i = std::get_if<Cmp>(&instr))         return bin(i->dst, i->lhs, i->rhs, VRegType::Uint8);
    if (auto* i = std::get_if<Convert>(&instr))     return un(i->dst, i->src, i->to);
    if (auto* i = std::get_if<CallC>(&instr))       return call(i->callee, i->args, i->dsts, i->retTypes);
    if (auto* i = std::get_if<CallPln>(&instr))     return call(std::nullopt, i->args, i->dsts, i->retTypes);
    if (auto* i = std::get_if<CallSys>(&instr))     return call(std::nullopt, i->args, i->dsts, i->retTypes);
    if (auto* i = std::get_if<RetPln>(&instr))      return O{i->rets, {}};
    if (auto* i = std::get_if<CondJmp>(&instr))     return O{{i->cond}, {}};
    if (auto* i = std::get_if<CmpJmp>(&instr))      return O{{i->lhs, i->rhs}, {}};
    if (auto* i = std::get_if<MaskJmp>(&instr))     return O{{i->src}, {}};
    if (auto* i = std::get_if<Mov>(&instr))         return un(i->dst, i->src, i->type);
    if (auto* i = std::get_if<CMov>(&instr))        return O{{i->src, i->lhs, i->rhs, i->dst}, {{i->dst, i->type}}};
    if (auto* i = std::get_if<Copy>(&instr))        return un(i->dst, i->src, i->type);
    if (auto* i = std::get_if<DerefLoadIdx>(&instr))  return bin(i->dst, i->base, i->idx, i->type);
    if (auto* i = std::get_if<DerefStoreIdx>(&instr)) return O{{i->base, i->idx, i->src}, {}};
    if (auto* i = std::get_if<CalcAddrIdx>(&instr))   return bin(i->dst, i->base, i->idx, VRegType::Ptr64);
    if (auto* i = std::get_if<DerefLoad>(&instr))   return un(i->dst, i->ptr, i->type);
    if (auto* i = std::get_if<DerefStore>(&instr))  return O{{i->ptr, i->src}, {}};
    if (auto* i = std::get_if<CalcAddr>(&instr))    return un(i->dst, i->ptr, VRegType::Ptr64);
    if (auto* i = std::get_if<LeaLocal>(&instr))    return un(i->dst, i->local, VRegType::Ptr64);
    if (auto* i = std::get_if<FrameAddr>(&instr))   return def(i->dst, VRegType::Ptr64);
    if (auto* i = std::get_if<DerefUpdate>(&instr)) {
        if (i->idx < 0) return O{{i->ptr, i->src}, {}};
        return O{{i->ptr, i->idx, i->src}, {}};
    }
    return {};
} // LCOV_EXCL_BR_LINE

// The instruction reading `to`'s values in place of its keys.
inline void renameReads(VInstr& instr, const std::map<VReg, VReg>& to)
{
    auto r = [&](VReg& v) {
        if (auto it = to.find(v); it != to.end()) v = it->second;
    };
    std::visit([&](auto& i) {
        if constexpr (requires { i.src = 0; }) r(i.src);
        if constexpr (requires { i.lhs; i.rhs; }) { r(i.lhs); r(i.rhs); }
        if constexpr (requires { i.lo; i.hi; }) { r(i.lo); r(i.hi); }
        if constexpr (requires { i.len; }) r(i.len);
        if constexpr (requires { i.mask; }) r(i.mask);
        if constexpr (requires { i.base; }) r(i.base);
        if constexpr (requires { i.idx; }) r(i.idx);
        if constexpr (requires { i.ptr; }) r(i.ptr);
        if constexpr (requires { i.cond; }) r(i.cond);
        if constexpr (requires { i.args; }) for (VReg& a : i.args) r(a);
        if constexpr (requires { i.rets; }) for (VReg& v : i.rets) r(v);
        if constexpr (requires { i.callee; }) { if (i.callee) r(*i.callee); }
    }, instr);
}

// SysV argument placement, shared by the register allocator's argument hints
// and the x86 emitter: each arg's index in its class's register sequence, or
// -1 for the stack. A struct goes to the stack whole when its eightbytes don't
// all fit in the remaining registers (or it is MEMORY class); later args still
// take the registers left free.
inline vector<int> placeCallArgs(const vector<VRegType>& types, const vector<StructArgSpan>& spans,
                                 int nIntRegs, int nFltRegs)
{
    vector<int> slots(types.size(), -1);
    int nextInt = 0, nextFlt = 0;
    size_t span = 0;
    for (size_t i = 0; i < types.size(); ) {
        if (span < spans.size() && spans[span].first == i) {
            const StructArgSpan& s = spans[span++];
            int nInt = 0, nFlt = 0;
            for (size_t k = i; k < i + s.count; k++)
                (isFloat(types[k]) ? nFlt : nInt)++;
            if (!s.inMemory && nextInt + nInt <= nIntRegs && nextFlt + nFlt <= nFltRegs)
                for (size_t k = i; k < i + s.count; k++)
                    slots[k] = isFloat(types[k]) ? nextFlt++ : nextInt++;
            i += s.count;
            continue;
        }
        if (isFloat(types[i]))     { if (nextFlt < nFltRegs) slots[i] = nextFlt++; }
        else if (!isX87(types[i])) { if (nextInt < nIntRegs) slots[i] = nextInt++; }
        i++;
    }
    return slots;
}

// Each stack argument's offset from the bottom of the argument area (-1 for
// one in a register), and the area's size. A flo80 takes 16 bytes and, like a
// struct of that alignment, starts at a 16-byte boundary.
inline vector<int> placeStackArgs(const vector<VRegType>& types, const vector<StructArgSpan>& spans,
                                  const vector<int>& slots, int& bytes)
{
    vector<int> offsets(types.size(), -1);
    int at = 0;
    size_t span = 0;
    for (size_t i = 0; i < types.size(); ) {
        if (span < spans.size() && spans[span].first == i) {
            const StructArgSpan& s = spans[span++];
            if (slots[i] < 0) {
                at = (at + s.align - 1) / s.align * s.align;
                for (size_t k = i; k < i + s.count; k++, at += 8) offsets[k] = at;
            }
            i += s.count;
            continue;
        }
        if (slots[i] < 0) {
            int size = isX87(types[i]) ? 16 : 8;
            at = (at + size - 1) / size * size;
            offsets[i] = at;
            at += size;
        }
        i++;
    }
    bytes = (at + 15) & ~15;
    return offsets;
}

// -------- Program structure --------

struct VStringLiteral {
    string label;
    string value;
};

struct VFloatLiteral {
    string   label;
    string   value;   // decimal string e.g. "3.14"
    VRegType type;
};

struct FrameBlock { int size; int align; };
struct StaticBlock {
    string label; int size; int align; bool isExport = false;
    VRegType dataType = VRegType::Uint8;
    vector<string> data;  // initial element values, emitted in .data; empty for .bss
};

// A basic block: entered only at its start, left only at its end.
struct VBlock {
    string         label;   // empty: reached only by falling into it
    vector<VInstr> instrs;
    vector<int>    succs;   // indices into VFunc::blocks
};

inline bool endsBlock(const VInstr& i)
{
    return std::holds_alternative<Jmp>(i) || std::holds_alternative<CondJmp>(i) || std::holds_alternative<CmpJmp>(i)
        || std::holds_alternative<MaskJmp>(i) || std::holds_alternative<RetPln>(i);
}

// Where a jump goes. Null for any other instruction.
inline const string* jumpTarget(const VInstr& i)
{
    if (auto* j = std::get_if<Jmp>(&i))     return &j->label;
    if (auto* j = std::get_if<CondJmp>(&i)) return &j->label;
    if (auto* j = std::get_if<CmpJmp>(&i))  return &j->label;
    if (auto* j = std::get_if<MaskJmp>(&i)) return &j->label;
    return nullptr;
}

struct VFunc {
    string         name;
    vector<VBlock> blocks;  // blocks[0] is the entry, which no jump targets
    vector<FrameBlock> frameBlocks;   // stack-frame storage of `$` variables, indexed by FrameAddr::block
    bool           isExport = false;  // true for export func
    vector<std::pair<VReg, VRegType>> params;  // (vreg, type) in arg order
    // The entry branches to a block that returns calling nothing (quickExit)
    // and to one only it reaches (framedFrom), whose start may build the frame
    // instead of the entry. -1: none.
    int            framedFrom = -1;
    int            quickExit = -1;

    // Appends an instruction, in a new block after a jump or a return.
    void emit(VInstr instr)
    {
        if (blocks.empty() || (!blocks.back().instrs.empty() && endsBlock(blocks.back().instrs.back())))
            blocks.push_back({});
        blocks.back().instrs.push_back(std::move(instr));
    } // LCOV_EXCL_BR_LINE

    // Starts the block a jump to `name` reaches.
    void label(const string& name)
    {
        if (blocks.empty()) blocks.push_back({});
        blocks.push_back({name});
    } // LCOV_EXCL_BR_LINE

    // The labels a jump from the same or a later block reaches, each with
    // whether another loop is inside its loop.
    std::map<string, bool> loopHeads() const
    {
        std::map<string, size_t> at, last;
        for (size_t b = 0; b < blocks.size(); b++) {
            if (!blocks[b].label.empty()) at[blocks[b].label] = b;
            const string* to = blocks[b].instrs.empty() ? nullptr : jumpTarget(blocks[b].instrs.back());
            if (to && at.count(*to)) last[*to] = b;
        }
        std::map<string, bool> heads;
        for (auto& [head, end] : last) {
            bool& outer = heads[head] = false;
            for (auto& [other, otherEnd] : last)
                if (at.at(other) > at.at(head) && at.at(other) <= end) outer = true;
        }
        return heads;
    } // LCOV_EXCL_BR_LINE

    // Sets each block's successors from its last instruction.
    void linkBlocks()
    {
        std::map<string, int> at;
        for (int b = 0; b < (int)blocks.size(); b++)
            if (!blocks[b].label.empty()) at[blocks[b].label] = b;
        for (int b = 0; b < (int)blocks.size(); b++) {
            VBlock& blk = blocks[b];
            blk.succs.clear();
            const VInstr* last = blk.instrs.empty() ? nullptr : &blk.instrs.back();
            if (auto* j = last ? std::get_if<Jmp>(last) : nullptr) {
                blk.succs.push_back(at.at(j->label));
                continue;
            }
            if (last && std::holds_alternative<RetPln>(*last)) continue;
            if (auto* cj = last ? std::get_if<CondJmp>(last) : nullptr) blk.succs.push_back(at.at(cj->label));
            if (auto* cj = last ? std::get_if<CmpJmp>(last) : nullptr) blk.succs.push_back(at.at(cj->label));
            if (auto* mj = last ? std::get_if<MaskJmp>(last) : nullptr) blk.succs.push_back(at.at(mj->label));
            if (b + 1 < (int)blocks.size()) blk.succs.push_back(b + 1);
        }
    }
};

struct VProg {
    vector<VStringLiteral> data;       // .rodata string literals
    vector<VFloatLiteral>  floatData;  // .rodata float literals
    vector<StaticBlock>    bss;        // .bss global slots and storage
    vector<VFunc>          funcs;      // .text
};
