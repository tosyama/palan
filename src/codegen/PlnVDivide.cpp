/// Integer division and remainder by a constant, as multiplications and shifts.
///
/// @file PlnVDivide.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransform.h"
#include <cstdint>
#include <map>
#include <optional>

using namespace std;

namespace {

typedef unsigned __int128 u128;
typedef __int128 s128;

// Appends the instructions of one rewritten division, each to a new VReg.
struct Emitter {
    vector<VInstr>& out;
    VReg& next;

    VReg imm(VRegType t, long long v) { VReg r = next++; out.push_back(MovImm{r, t, v}); return r; }
    VReg convert(VReg x, VRegType from, VRegType to) {
        if (from == to) return x;
        VReg r = next++; out.push_back(Convert{r, x, from, to}); return r;
    }
    VReg add(VReg a, VReg b, VRegType t) { VReg r = next++; out.push_back(Add{r, a, b, t}); return r; }
    VReg sub(VReg a, VReg b, VRegType t) { VReg r = next++; out.push_back(Sub{r, a, b, t}); return r; }
    VReg mul(VReg a, VReg b, VRegType t) { VReg r = next++; out.push_back(Mul{r, a, b, t}); return r; }
    VReg mulHigh(VReg a, VReg b, VRegType t) { VReg r = next++; out.push_back(MulHigh{r, a, b, t}); return r; }
    VReg bitAnd(VReg a, VReg b, VRegType t) { VReg r = next++; out.push_back(BitAnd{r, a, b, t}); return r; }
    VReg shift(VReg x, int count, ShiftOp op, VRegType t) {
        VReg r = next++; out.push_back(ShiftImm{r, x, count, op, t}); return r;
    }
};

bool isPow2(uint64_t d) { return (d & (d - 1)) == 0; }

// x / d for d >= 3 not a power of two, x of the unsigned type t of N bits:
// with l = ceil(log2 d), m = floor(2^(N+l) / d) + 1 (< 2^(N+1)) gives
// x / d = (x * m) >> (N + l) for every x (Granlund and Montgomery).
VReg unsignedQuotient(VReg x, uint64_t d, VRegType t, Emitter& e)
{
    int n = intWidth(t) * 8;
    int l = 64 - __builtin_clzll(d - 1);
    // floor(2^k / d) is floor((2^k - 1) / d), d not a power of two; 2^128 has no u128.
    u128 below = n + l == 128 ? ~(u128)0 : ((u128)1 << (n + l)) - 1;
    u128 m = below / d + 1;
    // x * m / 2^(N+l) is x * (m/2) / 2^(N+l-1): a smaller multiplier may fit
    // where m does not.
    while (l > 0 && !(m & 1)) { m >>= 1; l--; }
    const VRegType u64 = VRegType::Uint64;
    if (n < 64) {
        VReg z = e.convert(x, t, u64);
        VReg q;
        // The product fits 64 bits, except for some 32-bit divisors: the high
        // half of the product with m moved to the top bits is the same quotient.
        if (n < 32 || m < ((u128)1 << 32))
            q = e.shift(e.mul(z, e.imm(u64, (long long)(uint64_t)m), u64), n + l, ShiftOp::Shr, u64);
        else
            q = e.mulHigh(z, e.imm(u64, (long long)(uint64_t)(m << (64 - n - l))), u64);
        return e.convert(q, u64, t);
    }
    if (m < ((u128)1 << 64)) {
        VReg h = e.mulHigh(x, e.imm(u64, (long long)(uint64_t)m), u64);
        return l ? e.shift(h, l, ShiftOp::Shr, u64) : h;
    }
    // m has 65 bits: x * (m - 2^64) is added to x, halving first so it does not overflow.
    // m was not halved above, as it would then be below 2^64, so l >= 2 (d >= 3).
    VReg h = e.mulHigh(x, e.imm(u64, (long long)(uint64_t)(m - ((u128)1 << 64))), u64);
    VReg half = e.shift(e.sub(x, h, u64), 1, ShiftOp::Shr, u64);
    VReg q = e.add(half, h, u64);
    return e.shift(q, l - 1, ShiftOp::Shr, u64);
}

struct SignedMagic { long long m; int s; };

// The multiplier, as an N-bit signed integer, and the shift of x / d for d
// not 0, 1 or -1 (Hacker's Delight, figure 10-1).
SignedMagic signedMagic(long long d, int n)
{
    u128 two = (u128)1 << (n - 1);
    u128 ad = d < 0 ? (u128)(-(s128)d) : (u128)d;
    u128 t = two + (d < 0 ? 1 : 0);
    u128 anc = t - 1 - t % ad;
    int p = n - 1;
    u128 q1 = two / anc, r1 = two - q1 * anc;
    u128 q2 = two / ad, r2 = two - q2 * ad;
    u128 delta;
    do {
        p++;
        q1 *= 2; r1 *= 2;
        if (r1 >= anc) { q1++; r1 -= anc; }
        q2 *= 2; r2 *= 2;
        if (r2 >= ad) { q2++; r2 -= ad; }
        delta = ad - r2;
    } while (q1 < delta || (q1 == delta && r1 == 0));
    u128 mask = n == 64 ? (u128)~0ULL : ((u128)1 << n) - 1;
    u128 m = (q2 + 1) & mask;
    if (d < 0) m = (u128)(-(s128)m) & mask;
    uint64_t bits = (uint64_t)m;
    if (n < 64 && (bits >> (n - 1))) bits |= ~(uint64_t)mask;
    return {(long long)bits, p - n};
}

// x / d, truncated toward zero, for d not 0, 1, -1 or a positive power of two.
VReg signedQuotient(VReg x, long long d, VRegType t, Emitter& e)
{
    int n = intWidth(t) * 8;
    SignedMagic g = signedMagic(d, n);
    const VRegType s64 = VRegType::Int64;
    VReg h;
    if (n < 64) {
        // The multiplier with the adjustment by x folded in: x * (m + 2^N) >> N
        // is the high half plus x. The product fits 64 bits.
        long long m = g.m;
        if (d > 0 && g.m < 0) m += 1LL << n;
        if (d < 0 && g.m > 0) m -= 1LL << n;
        VReg wide = e.convert(x, t, s64);
        h = e.shift(e.mul(wide, e.imm(s64, m), s64), n + g.s, ShiftOp::Sar, s64);
    } else {
        h = e.mulHigh(x, e.imm(s64, g.m), s64);
        if (d > 0 && g.m < 0) h = e.add(h, x, s64);
        if (d < 0 && g.m > 0) h = e.sub(h, x, s64);
        if (g.s) h = e.shift(h, g.s, ShiftOp::Sar, s64);
    }
    // A negative quotient was rounded down: one more truncates it toward zero.
    VReg q = e.add(h, e.shift(h, 63, ShiftOp::Shr, s64), s64);
    return e.convert(q, s64, t);
}

// Division by 2^k truncates toward zero, while an arithmetic shift rounds
// toward negative infinity: a negative dividend first gets 2^k - 1 added.
VReg pow2Quotient(VReg x, int k, VRegType t, Emitter& e)
{
    if (!isSignedInt(t)) return e.shift(x, k, ShiftOp::Shr, t);
    int bits = intWidth(t) * 8;
    VReg sign = e.shift(x, bits - 1, ShiftOp::Sar, t);
    VReg bias = e.shift(sign, bits - k, ShiftOp::Shr, t);
    return e.shift(e.add(x, bias, t), k, ShiftOp::Sar, t);
}

// The value of x / d or x % d, or none where the division instruction stays:
// for 0 and for -1, whose trap on the type's minimum it would then share.
optional<VReg> expand(VReg x, long long value, VRegType t, bool isMod, Emitter& e)
{
    int n = intWidth(t) * 8;
    uint64_t mask = n == 64 ? ~0ULL : (1ULL << n) - 1;
    uint64_t ud = (uint64_t)value & mask;
    bool sign = isSignedInt(t);
    long long sd = sign && n < 64 && (ud >> (n - 1)) ? (long long)(ud | ~mask) : (long long)ud;
    if (ud == 0 || (sign && sd == -1)) return nullopt;
    if (ud == 1) return isMod ? e.imm(t, 0) : x;
    VReg q;
    if ((!sign || sd > 0) && isPow2(ud)) {
        int k = __builtin_ctzll(ud);
        if (isMod && !sign) return e.bitAnd(x, e.imm(t, (long long)(ud - 1)), t);
        q = pow2Quotient(x, k, t, e);
        if (isMod) return e.sub(x, e.shift(q, k, ShiftOp::Shl, t), t);
        return q;
    }
    q = sign ? signedQuotient(x, sd, t, e) : unsignedQuotient(x, ud, t, e);
    if (!isMod) return q;
    return e.sub(x, e.mul(q, e.imm(t, sign ? sd : (long long)ud), t), t);
}

void setDst(VInstr& instr, VReg dst)
{
    visit([&](auto& i) { if constexpr (requires { i.dst = dst; }) i.dst = dst; }, instr);
}

} // namespace

void expandConstDivs(VFunc& func)
{
    map<VReg, int> defs;
    map<VReg, long long> imm;
    VReg next = 0;
    for (auto& [v, t] : func.params) next = max(next, v + 1);
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            VOperands ops = operandsOf(instr);
            for (auto& [v, t] : ops.writes) { defs[v]++; next = max(next, v + 1); }
            for (VReg v : ops.reads) next = max(next, v + 1);
            if (auto* m = get_if<MovImm>(&instr)) imm[m->dst] = m->value;
        }

    for (auto& b : func.blocks) {
        vector<VInstr> instrs;
        for (auto& instr : b.instrs) {
            auto* dv = get_if<Div>(&instr);
            auto* md = get_if<Mod>(&instr);
            VReg dst = dv ? dv->dst : md ? md->dst : -1;
            VReg lhs = dv ? dv->lhs : md ? md->lhs : -1;
            VReg rhs = dv ? dv->rhs : md ? md->rhs : -1;
            VRegType t = dv ? dv->type : md ? md->type : VRegType::Ptr64;
            if (dst < 0 || isFloat(t) || isX87(t) || t == VRegType::Ptr64 || defs[rhs] != 1 || !imm.count(rhs)) {
                instrs.push_back(move(instr));
                continue;
            }
            size_t first = instrs.size();
            Emitter e{instrs, next};
            optional<VReg> r = expand(lhs, imm[rhs], t, md != nullptr, e);
            if (!r) {
                instrs.push_back(move(instr));
                continue;
            }
            // The last instruction made the value: it defines dst instead.
            if (instrs.size() > first && operandsOf(instrs.back()).writes[0].first == *r)
                setDst(instrs.back(), dst);
            else
                instrs.push_back(Copy{dst, *r, t});
        }
        b.instrs = move(instrs);
    }
}
