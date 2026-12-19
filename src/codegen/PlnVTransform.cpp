/// Transforms of VProg.
///
/// @file PlnVTransform.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransform.h"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>

using namespace std;

static bool isIntType(VRegType t)
{
    return !isFloat(t) && !isX87(t) && t != VRegType::Vec128;
}

void transformFunc(VFunc& func, const PlnTarget& target, bool release)
{
    dropUnreachableBlocks(func);
    expandMathCalls(func, target);
    expandCopies(func, target);
    foldAddrOffsets(func);
    forwardFrameStores(func);
    foldConstants(func);
    expandConstDivs(func);
    foldIndexOffsets(func);
    threadJumps(func);
    removeDeadDefs(func);
    // Values kept across a loop crowd its registers, and a large function
    // then often takes allocation twice.
    if (release) hoistInvariants(func);
    eliminateCommonExprs(func);
    narrowCompares(func);
    fuseCmpJmps(func);
    selectMoves(func);
    straightenJumps(func);
    fuseMemUpdates(func);
    rematFrameAddrs(func);
    if (release) deferFrame(func);
}

void dropUnreachableBlocks(VFunc& func)
{
    for (size_t b = 1; b < func.blocks.size();) {
        auto& prev = func.blocks[b - 1].instrs;
        bool reached = !func.blocks[b].label.empty() || prev.empty()
                    || !(holds_alternative<Jmp>(prev.back()) || holds_alternative<RetPln>(prev.back()));
        if (reached) b++;
        else func.blocks.erase(func.blocks.begin() + b);
    }
    func.linkBlocks();
}

static map<VReg, int> defCounts(const VFunc& func)
{
    map<VReg, int> defs;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (auto& [v, t] : operandsOf(instr).writes) defs[v]++;
    return defs;
}

void foldAddrOffsets(VFunc& func)
{
    map<VReg, int> defs = defCounts(func);
    map<VReg, pair<VReg, int>> from;  // an address -> (pointer, offset)
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            if (auto* ca = get_if<CalcAddr>(&instr); ca && defs[ca->dst] == 1 && defs[ca->ptr] <= 1)
                from[ca->dst] = {ca->ptr, ca->offset};
            else if (auto* c = get_if<Copy>(&instr); c && c->type == VRegType::Ptr64
                     && defs[c->dst] == 1 && defs[c->src] <= 1)
                from[c->dst] = {c->src, 0};
        }
    auto resolve = [&](VReg& ptr, int& offset) {
        for (auto it = from.find(ptr); it != from.end(); it = from.find(ptr)) {
            ptr = it->second.first;
            offset += it->second.second;
        }
    };
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            if (auto* l = get_if<DerefLoad>(&instr)) resolve(l->ptr, l->offset);
            else if (auto* s = get_if<DerefStore>(&instr); s && s->src != s->ptr) resolve(s->ptr, s->offset);
            else if (auto* ca = get_if<CalcAddr>(&instr)) resolve(ca->ptr, ca->offset);
        }

    map<VReg, int> reads;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (VReg v : operandsOf(instr).reads) reads[v]++;
    for (auto& b : func.blocks)
        b.instrs.erase(remove_if(b.instrs.begin(), b.instrs.end(), [&](const VInstr& instr) {
            if (auto* ca = get_if<CalcAddr>(&instr)) return from.count(ca->dst) && !reads[ca->dst];
            if (auto* c = get_if<Copy>(&instr)) return from.count(c->dst) && !reads[c->dst];
            return false;
        }), b.instrs.end());
}

void rematFrameAddrs(VFunc& func)
{
    if (func.frameBlocks.empty()) return;
    map<VReg, int> defs = defCounts(func);
    map<VReg, int> blockOf;
    VReg next = 0;
    for (auto& [v, t] : func.params) next = max(next, v + 1);
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            VOperands ops = operandsOf(instr);
            for (auto& [v, t] : ops.writes) next = max(next, v + 1);
            for (VReg v : ops.reads) next = max(next, v + 1);
            if (auto* fa = get_if<FrameAddr>(&instr); fa && defs[fa->dst] == 1) blockOf[fa->dst] = fa->block;
        }
    if (blockOf.empty()) return;

    for (auto& b : func.blocks) {
        vector<VInstr> instrs;
        for (auto& instr : b.instrs) {
            auto again = [&](VReg& v) {
                auto it = blockOf.find(v);
                if (it == blockOf.end()) return;
                v = next++;
                instrs.push_back(FrameAddr{v, it->second});
            };
            if (auto* l = get_if<DerefLoad>(&instr)) again(l->ptr);
            else if (auto* s = get_if<DerefStore>(&instr)) { again(s->ptr); again(s->src); }
            else if (auto* ca = get_if<CalcAddr>(&instr)) again(ca->ptr);
            else if (auto* c = get_if<Copy>(&instr)) again(c->src);
            else if (auto* m = get_if<Mov>(&instr)) again(m->src);
            else if (auto* c = get_if<CallC>(&instr)) { for (VReg& a : c->args) again(a); }
            else if (auto* c = get_if<CallPln>(&instr)) { for (VReg& a : c->args) again(a); }
            instrs.push_back(move(instr));
        }
        b.instrs = move(instrs);
    }
}

void narrowCompares(VFunc& func)
{
    map<VReg, int> defs = defCounts(func);
    map<VReg, int> reads;
    map<VReg, const Convert*> widened;
    map<VReg, MovImm*> consts;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            for (VReg v : operandsOf(instr).reads) reads[v]++;
            if (auto* c = get_if<Convert>(&instr); c && isIntType(c->from) && isIntType(c->to)
                    && intWidth(c->from) < intWidth(c->to) && (!isSignedInt(c->from) || isSignedInt(c->to)))
                widened[c->dst] = c;
            else if (auto* m = get_if<MovImm>(&instr))
                consts[m->dst] = m;
        }
    // The extension keeps the order of the values it extends, among themselves
    // and against a constant the narrow type holds.
    auto holds = [](VRegType t, long long v) {
        int bits = intWidth(t) * 8;
        if (isSignedInt(t)) return v >= -(1LL << (bits - 1)) && v < (1LL << (bits - 1));
        return v >= 0 && v < (1LL << bits);
    };
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            auto* c = get_if<Cmp>(&instr);
            if (!c) continue;
            for (auto [wide, other] : {pair{&c->lhs, &c->rhs}, pair{&c->rhs, &c->lhs}}) {
                auto w = widened.find(*wide);
                auto k = consts.find(*other);
                if (w == widened.end() || k == consts.end() || defs[*wide] != 1 || defs[*other] != 1
                        || reads[*other] != 1 || !holds(w->second->from, k->second->value))
                    continue;
                *wide = w->second->src;
                k->second->type = w->second->from;
                c->type = w->second->from;
                break;
            }
        }
}

void fuseCmpJmps(VFunc& func)
{
    map<VReg, int> reads;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (VReg v : operandsOf(instr).reads) reads[v]++;

    for (auto& b : func.blocks) {
        size_t n = b.instrs.size();
        if (n < 2) continue;
        auto* c = get_if<Cmp>(&b.instrs[n - 2]);
        auto* j = get_if<CondJmp>(&b.instrs[n - 1]);
        if (!c || !j || j->cond != c->dst || reads[c->dst] != 1) continue;
        CmpJmp cj{j->label, c->op, c->lhs, c->rhs, c->type, j->jumpIfZero};
        b.instrs.pop_back();
        b.instrs.back() = move(cj);
    }

    // x & y compared with 0, and read by nothing else, is a test of x by y.
    map<VReg, int> defs = defCounts(func);
    set<VReg> zero;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* m = get_if<MovImm>(&instr); m && m->value == 0 && defs[m->dst] == 1) zero.insert(m->dst);
    for (auto& b : func.blocks) {
        auto* cj = b.instrs.empty() ? nullptr : get_if<CmpJmp>(&b.instrs.back());
        if (!cj || (cj->op != "==" && cj->op != "!=") || !isIntType(cj->type) || !zero.count(cj->rhs)
                || reads[cj->lhs] != 1)
            continue;
        size_t k = b.instrs.size() - 1;
        auto writesLhs = [&](const VInstr& i) {
            for (auto& [v, t] : operandsOf(i).writes) if (v == cj->lhs) return true;
            return false;
        };
        while (k-- > 0 && !writesLhs(b.instrs[k])) {}
        if (k == SIZE_MAX || !holds_alternative<BitAnd>(b.instrs[k])) continue;
        BitAnd a = get<BitAnd>(b.instrs[k]);
        // What it tests must still hold the values it was anded from.
        bool changed = false;
        for (size_t i = k + 1; i + 1 < b.instrs.size(); i++)
            for (auto& [v, t] : operandsOf(b.instrs[i]).writes) changed |= v == a.lhs || v == a.rhs;
        if (changed) continue;
        cj->lhs = a.lhs;
        cj->rhs = a.rhs;
        cj->test = true;
        b.instrs.erase(b.instrs.begin() + k);
    }
}

void expandCopies(VFunc& func, const PlnTarget& target)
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
            auto* c = get_if<CallC>(&instr);
            long long size = -1;
            if (c && c->name == "memcpy" && !c->callee && c->args.size() == 3 && c->dsts.empty()
                    && defs[c->args[2]] == 1 && imm.count(c->args[2]))
                size = imm[c->args[2]];
            if (size < 0 || size > target.inlineCopyLimit) {
                instrs.push_back(move(instr));
                continue;
            }
            VReg to = c->args[0], from = c->args[1];
            int off = 0;
            for (int w : {16, 8, 4, 2, 1}) {
                if (w > target.moveWidth) continue;
                VRegType t = w == 16 ? VRegType::Vec128 : w == 8 ? VRegType::Int64
                           : w == 4 ? VRegType::Int32 : w == 2 ? VRegType::Int16 : VRegType::Int8;
                for (; size - off >= w; off += w) {
                    VReg v = next++;
                    instrs.push_back(DerefLoad{v, from, off, t});
                    instrs.push_back(DerefStore{to, off, v, t});
                }
            }
        }
        b.instrs = move(instrs);
    }
}

void expandMathCalls(VFunc& func, const PlnTarget& target)
{
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            auto* c = get_if<CallC>(&instr);
            if (!c || c->callee || c->args.size() != 1 || c->dsts.size() != 1) continue;
            VRegType t = c->name.back() == 'f' ? VRegType::Float32 : VRegType::Float64;
            if (c->retTypes[0] != t) continue;
            if ((c->name == "fabsf" || c->name == "fabs") && target.floatAbs)
                instr = Abs{c->dsts[0], c->args[0], t};
            else if ((c->name == "sqrtf" || c->name == "sqrt") && target.floatSqrt)
                instr = Sqrt{c->dsts[0], c->args[0], t, c->name};
        }
}

static int sizeOf(VRegType t)
{
    if (t == VRegType::Float32) return 4;
    if (t == VRegType::Float64) return 8;
    if (t == VRegType::Float80 || t == VRegType::Vec128) return 16;
    return intWidth(t);
}

// v as an integer of type t holds it.
static long long wrapTo(unsigned long long v, VRegType t)
{
    int bits = intWidth(t) * 8;
    if (bits == 64) return (long long)v;
    v &= (1ULL << bits) - 1;
    if (isSignedInt(t) && (v >> (bits - 1))) v |= ~((1ULL << bits) - 1);
    return (long long)v;
}

// v, an integer of type t, shifted or rotated by 0 < count < its width.
static unsigned long long shifted(ShiftOp op, unsigned long long v, int count, VRegType t)
{
    int bits = intWidth(t) * 8;
    unsigned long long mask = bits == 64 ? ~0ULL : (1ULL << bits) - 1;
    unsigned long long u = v & mask;
    switch (op) {
        case ShiftOp::Shl: return u << count;
        case ShiftOp::Shr: return u >> count;
        case ShiftOp::Sar: return (unsigned long long)((long long)v >> count);
        case ShiftOp::Rol: return (u << count | u >> (bits - count)) & mask;
        case ShiftOp::Ror: return (u >> count | u << (bits - count)) & mask;
    }
    return 0; // LCOV_EXCL_LINE
}

void foldConstants(VFunc& func)
{
    map<VReg, int> defs = defCounts(func);
    map<VReg, long long> known;
    auto isNum = [](VRegType t) { return isIntType(t) && t != VRegType::Ptr64; };
    auto value = [&](VReg v) -> optional<unsigned long long> {
        auto it = known.find(v);
        if (it == known.end()) return nullopt;
        return (unsigned long long)it->second;
    };
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            optional<pair<VReg, VRegType>> dst;
            optional<unsigned long long> v;
            visit([&](auto& i) {
                using T = decay_t<decltype(i)>;
                if constexpr (is_same_v<T, MovImm>) {
                    if (isNum(i.type)) { dst = {i.dst, i.type}; v = (unsigned long long)i.value; }
                }
                else if constexpr (is_same_v<T, Copy>) {
                    if (isNum(i.type)) { dst = {i.dst, i.type}; v = value(i.src); }
                }
                else if constexpr (is_same_v<T, Convert>) {
                    if (isNum(i.from) && isNum(i.to)) { dst = {i.dst, i.to}; v = value(i.src); }
                }
                else if constexpr (is_same_v<T, Neg> || is_same_v<T, BitNot>) {
                    if (isNum(i.type)) {
                        dst = {i.dst, i.type};
                        if (auto a = value(i.src)) v = is_same_v<T, Neg> ? 0 - *a : ~*a;
                    }
                }
                else if constexpr (is_same_v<T, Add> || is_same_v<T, Sub> || is_same_v<T, Mul>
                                   || is_same_v<T, BitAnd> || is_same_v<T, BitOr> || is_same_v<T, BitXor>) {
                    if (isNum(i.type)) {
                        dst = {i.dst, i.type};
                        auto a = value(i.lhs), c = value(i.rhs);
                        if (a && c) {
                            if constexpr (is_same_v<T, Add>) v = *a + *c;
                            else if constexpr (is_same_v<T, Sub>) v = *a - *c;
                            else if constexpr (is_same_v<T, Mul>) v = *a * *c;
                            else if constexpr (is_same_v<T, BitAnd>) v = *a & *c;
                            else if constexpr (is_same_v<T, BitOr>) v = *a | *c;
                            else v = *a ^ *c;
                        }
                        if constexpr (is_same_v<T, Sub>)
                            if (a && *a == 0 && !c) instr = Neg{i.dst, i.rhs, i.type};
                    }
                }
                else if constexpr (is_same_v<T, Shift>) {
                    if (auto n = value(i.rhs); n && isNum(i.type)) {
                        int count = *n & (intWidth(i.type) * 8 - 1);
                        dst = {i.dst, i.type};
                        auto a = value(i.lhs);
                        if (a) v = count ? shifted(i.op, *a, count, i.type) : *a;
                        if (count) instr = ShiftImm{i.dst, i.lhs, count, i.op, i.type};
                        else instr = Copy{i.dst, i.lhs, i.type};
                    }
                }
                else if constexpr (is_same_v<T, ShiftImm>) {
                    if (isNum(i.type)) {
                        dst = {i.dst, i.type};
                        if (auto a = value(i.src)) v = shifted(i.op, *a, i.count, i.type);
                    }
                }
            }, instr);
            if (!dst || !v || defs[dst->first] != 1) continue;
            long long w = wrapTo(*v, dst->second);
            known[dst->first] = w;
            instr = MovImm{dst->first, dst->second, w};
        }
    // A branch on a constant (`while true`) always goes one way.
    bool relink = false;
    for (auto& b : func.blocks) {
        auto* cj = b.instrs.empty() ? nullptr : get_if<CondJmp>(&b.instrs.back());
        if (!cj) continue;
        auto c = value(cj->cond);
        if (!c) continue;
        if ((*c == 0) == cj->jumpIfZero) b.instrs.back() = Jmp{cj->label};
        else b.instrs.pop_back();
        relink = true;
    }
    if (relink) func.linkBlocks();
}

void forwardFrameStores(VFunc& func)
{
    if (func.frameBlocks.empty()) return;

    map<VReg, int> defs;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (auto& [v, t] : operandsOf(instr).writes) defs[v]++;

    // The VRegs holding an address in a frame block, defined once: the block
    // and the offset into it.
    struct Place { int block; int offset; };
    map<VReg, Place> addr;
    for (bool changed = true; changed; ) {
        changed = false;
        auto put = [&](VReg dst, Place p) {
            if (defs[dst] != 1 || addr.count(dst)) return;
            addr[dst] = p;
            changed = true;
        };
        for (auto& b : func.blocks)
            for (auto& instr : b.instrs) {
                if (auto* fa = get_if<FrameAddr>(&instr)) put(fa->dst, {fa->block, 0});
                else if (auto* c = get_if<Copy>(&instr); c && addr.count(c->src)) put(c->dst, addr[c->src]);
                else if (auto* ca = get_if<CalcAddr>(&instr); ca && addr.count(ca->ptr))
                    put(ca->dst, {addr[ca->ptr].block, addr[ca->ptr].offset + ca->offset});
            }
    }

    // An address read anywhere but as the pointer of a load or a store at a
    // fixed offset, or to make another such address, escapes.
    vector<char> escaped(func.frameBlocks.size(), 0);
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            if (auto* fa = get_if<FrameAddr>(&instr); fa && !addr.count(fa->dst)) escaped[fa->block] = 1;
            multiset<VReg> reads;
            for (VReg v : operandsOf(instr).reads) if (addr.count(v)) reads.insert(v);
            auto allow = [&](VReg v) { if (auto it = reads.find(v); it != reads.end()) reads.erase(it); };
            if (auto* l = get_if<DerefLoad>(&instr)) {
                allow(l->ptr);
            } else if (auto* s = get_if<DerefStore>(&instr)) {
                allow(s->ptr);
            } else if (auto* c = get_if<Copy>(&instr); c && addr.count(c->dst)) {
                allow(c->src);
            } else if (auto* ca = get_if<CalcAddr>(&instr); ca && addr.count(ca->dst)) {
                allow(ca->ptr);
            }
            for (VReg v : reads) escaped[addr[v].block] = 1;
        }

    auto placeOf = [&](VReg ptr, int offset, Place& p) {
        auto it = addr.find(ptr);
        if (it == addr.end() || escaped[it->second.block]) return false;
        p = {it->second.block, it->second.offset + offset};
        return true;
    };

    // The VRegs holding two floats packed, with the halves; none assigned
    // again, so a half still holds what was packed. An inlined call's result
    // is a copy of one.
    set<VReg> params;
    for (auto& [v, t] : func.params) params.insert(v);
    auto fixed = [&](VReg v) { return defs[v] == (params.count(v) ? 0 : 1); };
    map<VReg, PackF32x2> packs;
    for (bool changed = true; changed; ) {
        changed = false;
        for (auto& b : func.blocks)
            for (auto& instr : b.instrs) {
                VReg dst;
                PackF32x2 pk;
                if (auto* p = get_if<PackF32x2>(&instr); p && fixed(p->lo) && fixed(p->hi)) {
                    dst = p->dst;
                    pk = *p;
                }
                else if (auto* c = get_if<Copy>(&instr); c && packs.count(c->src)) { dst = c->dst; pk = packs[c->src]; }
                else continue;
                if (defs[dst] != 1 || packs.count(dst)) continue;
                packs[dst] = pk;
                changed = true;
            }
    }

    // Within a basic block: the value stored at each place, while neither an
    // overlapping store nor a write to that value's VReg intervenes.
    struct Stored { VReg src; VRegType type; };
    for (auto& b : func.blocks) {
        map<pair<int, int>, Stored> known;  // (block, offset)
        for (auto& instr : b.instrs) {
            Place p;
            if (auto* s = get_if<DerefStore>(&instr); s && placeOf(s->ptr, s->offset, p)) {
                int end = p.offset + sizeOf(s->type);
                for (auto it = known.begin(); it != known.end(); ) {
                    bool overlaps = it->first.first == p.block && it->first.second < end
                                 && p.offset < it->first.second + sizeOf(it->second.type);
                    it = overlaps ? known.erase(it) : next(it);
                }
                known[{p.block, p.offset}] = {s->src, s->type};
                continue;
            }
            if (auto* l = get_if<DerefLoad>(&instr); l && placeOf(l->ptr, l->offset, p)) {
                auto it = known.find({p.block, p.offset});
                if (it != known.end() && it->second.type == l->type) {
                    instr = Copy{l->dst, it->second.src, l->type};
                } else if (l->type == VRegType::Float32) {
                    // Two floats stored packed, as a struct's eightbyte is, are
                    // read back one at a time.
                    for (int half : {0, 4}) {
                        auto pk = known.find({p.block, p.offset - half});
                        if (pk == known.end() || pk->second.type != VRegType::Float64) continue;
                        auto src = packs.find(pk->second.src);
                        if (src == packs.end()) continue;
                        instr = Copy{l->dst, half ? src->second.hi : src->second.lo, VRegType::Float32};
                        break;
                    }
                }
            }
            auto holds = [&](const Stored& st, VReg v) {
                if (st.src == v) return true;
                auto pk = packs.find(st.src);
                return pk != packs.end() && (pk->second.lo == v || pk->second.hi == v);
            };
            for (auto& [v, t] : operandsOf(instr).writes)
                for (auto it = known.begin(); it != known.end(); )
                    it = holds(it->second, v) ? known.erase(it) : next(it);
        }
    }

    // A block nothing loads from any more is not built: its stores and
    // addresses go, and so does its room in the frame.
    vector<char> dead(func.frameBlocks.size(), 0);
    for (size_t k = 0; k < dead.size(); k++) dead[k] = !escaped[k];
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* l = get_if<DerefLoad>(&instr); l && addr.count(l->ptr)) dead[addr[l->ptr].block] = 0;
    auto deadAddr = [&](VReg v) { auto it = addr.find(v); return it != addr.end() && dead[it->second.block]; };
    for (auto& b : func.blocks)
        b.instrs.erase(remove_if(b.instrs.begin(), b.instrs.end(), [&](const VInstr& instr) {
            if (auto* s = get_if<DerefStore>(&instr)) return deadAddr(s->ptr);
            if (auto* fa = get_if<FrameAddr>(&instr)) return deadAddr(fa->dst);
            if (auto* c = get_if<Copy>(&instr)) return deadAddr(c->dst);
            if (auto* ca = get_if<CalcAddr>(&instr)) return deadAddr(ca->dst);
            return false;
        }), b.instrs.end());
    vector<int> renumber(func.frameBlocks.size(), -1);
    vector<FrameBlock> kept;
    for (size_t k = 0; k < func.frameBlocks.size(); k++)
        if (!dead[k]) {
            renumber[k] = kept.size();
            kept.push_back(func.frameBlocks[k]);
        }
    func.frameBlocks = move(kept);
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* fa = get_if<FrameAddr>(&instr)) fa->block = renumber[fa->block];
}

// A local whose address is taken is read and written through the address too.
static set<VReg> addrTakenLocals(const VFunc& func)
{
    set<VReg> taken;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* ll = get_if<LeaLocal>(&instr)) taken.insert(ll->local);
    return taken;
} // LCOV_EXCL_LINE -- only exception cleanup is attributed here

void threadJumps(VFunc& func)
{
    set<VReg> taken = addrTakenLocals(func);
    map<string, size_t> at;
    for (size_t b = 0; b < func.blocks.size(); b++)
        if (!func.blocks[b].label.empty()) at[func.blocks[b].label] = b;

    // The integers known at the end of each block: set in it, or in the
    // blocks before it that it is reached only by falling from.
    map<VReg, unsigned long long> known;
    int added = 0;
    for (size_t b = 0; b < func.blocks.size(); b++) {
        VBlock& blk = func.blocks[b];
        bool fallsIn = b > 0 && blk.label.empty() && !func.blocks[b - 1].instrs.empty()
                    && !holds_alternative<Jmp>(func.blocks[b - 1].instrs.back())
                    && !holds_alternative<RetPln>(func.blocks[b - 1].instrs.back());
        if (!fallsIn) known.clear();
        for (auto& instr : blk.instrs) {
            optional<pair<VReg, unsigned long long>> value;
            auto mask = [](unsigned long long v, VRegType t) {
                int w = intWidth(t);
                return w >= 8 ? v : v & ((1ULL << (8 * w)) - 1);
            };
            if (auto* i = get_if<InitVar>(&instr); i && isIntType(i->type)) value = {{i->dst, mask(i->imm, i->type)}};
            else if (auto* m = get_if<MovImm>(&instr); m && isIntType(m->type)) value = {{m->dst, mask(m->value, m->type)}};
            else if (auto* c = get_if<Copy>(&instr); c && known.count(c->src)) value = {{c->dst, known[c->src]}};
            else if (auto* m = get_if<Mov>(&instr); m && known.count(m->src)) value = {{m->dst, known[m->src]}};
            for (auto& [v, t] : operandsOf(instr).writes) known.erase(v);
            if (value && !taken.count(value->first)) known.insert(*value);
        }

        auto* j = blk.instrs.empty() ? nullptr : get_if<Jmp>(&blk.instrs.back());
        if (!j) continue;
        size_t t = at.at(j->label);
        auto* cj = func.blocks[t].instrs.empty() ? nullptr : get_if<CondJmp>(&func.blocks[t].instrs.front());
        if (!cj || !known.count(cj->cond)) continue;
        if ((known[cj->cond] == 0) == cj->jumpIfZero) {
            j->label = cj->label;
            continue;
        }
        if (t + 1 >= func.blocks.size()) continue;
        string& next = func.blocks[t + 1].label;
        if (next.empty()) {
            next = ".Lthr." + func.name + "." + to_string(added++);
            at[next] = t + 1;
        }
        j->label = next;
    }
    func.linkBlocks();
}

// Whether the instruction is a computation whose value depends only on its
// operands: those exprKey gives a key.
static bool isComputation(const VInstr& instr)
{
    return holds_alternative<Add>(instr) || holds_alternative<Sub>(instr) || holds_alternative<Mul>(instr)
        || holds_alternative<Div>(instr) || holds_alternative<Mod>(instr) || holds_alternative<BitAnd>(instr)
        || holds_alternative<BitOr>(instr) || holds_alternative<BitXor>(instr) || holds_alternative<Shift>(instr)
        || holds_alternative<ShiftImm>(instr) || holds_alternative<Neg>(instr) || holds_alternative<BitNot>(instr)
        || holds_alternative<Convert>(instr) || holds_alternative<CalcAddrIdx>(instr);
}

// The key of a computation whose value depends only on its operands, given
// each operand's value number; none for anything else.
static optional<vector<long long>> exprKey(const VInstr& instr, const function<long long(VReg)>& val)
{
    long long kind = instr.index();
    return visit([&](auto& i) -> optional<vector<long long>> {
        using T = decay_t<decltype(i)>;
        auto ty = [](VRegType t) { return (long long)t; };
        if constexpr (is_same_v<T, Add> || is_same_v<T, Mul> || is_same_v<T, BitAnd> || is_same_v<T, BitOr>
                      || is_same_v<T, BitXor>) {
            long long a = val(i.lhs), b = val(i.rhs);
            return vector<long long>{kind, ty(i.type), min(a, b), max(a, b)};
        }
        else if constexpr (is_same_v<T, Sub> || is_same_v<T, Div> || is_same_v<T, Mod>)
            return vector<long long>{kind, ty(i.type), val(i.lhs), val(i.rhs)};
        else if constexpr (is_same_v<T, Shift>)
            return vector<long long>{kind, ty(i.type), (long long)i.op, val(i.lhs), val(i.rhs)};
        else if constexpr (is_same_v<T, ShiftImm>)
            return vector<long long>{kind, ty(i.type), (long long)i.op, i.count, val(i.src)};
        else if constexpr (is_same_v<T, Neg> || is_same_v<T, BitNot>)
            return vector<long long>{kind, ty(i.type), val(i.src)};
        else if constexpr (is_same_v<T, Convert>)
            return vector<long long>{kind, ty(i.from), ty(i.to), val(i.src)};
        else if constexpr (is_same_v<T, CalcAddrIdx>)
            return vector<long long>{kind, i.scale, i.offset, val(i.base), val(i.idx)};
        else return nullopt;
    }, instr);
}

void removeDeadDefs(VFunc& func)
{
    set<VReg> taken = addrTakenLocals(func);
    func.linkBlocks();
    size_t n = func.blocks.size();
    vector<set<VReg>> liveIn(n);
    auto liveOut = [&](size_t b) {
        set<VReg> live;
        for (int s : func.blocks[b].succs) live.insert(liveIn[s].begin(), liveIn[s].end());
        return live;
    }; // LCOV_EXCL_LINE -- only exception cleanup is attributed here
    auto step = [](set<VReg>& live, const VOperands& ops) {
        for (auto& [v, t] : ops.writes) live.erase(v);
        live.insert(ops.reads.begin(), ops.reads.end());
    };

    for (bool removed = true; removed; ) {
        removed = false;
        for (bool changed = true; changed; ) {
            changed = false;
            for (size_t b = n; b-- > 0; ) {
                set<VReg> live = liveOut(b);
                for (auto it = func.blocks[b].instrs.rbegin(); it != func.blocks[b].instrs.rend(); ++it)
                    step(live, operandsOf(*it));
                if (live != liveIn[b]) {
                    liveIn[b] = move(live);
                    changed = true;
                }
            }
        }

        // From the last block back, so a predecessor sees what its
        // successors no longer read.
        for (size_t b = n; b-- > 0; ) {
            set<VReg> live = liveOut(b);
            vector<VInstr>& instrs = func.blocks[b].instrs;
            vector<char> dead(instrs.size(), 0);
            for (size_t k = instrs.size(); k-- > 0; ) {
                VInstr& instr = instrs[k];
                VOperands ops = operandsOf(instr);
                // A division may trap, as it would have.
                bool pure = holds_alternative<Copy>(instr) || holds_alternative<Mov>(instr)
                         || holds_alternative<PackF32x2>(instr) || holds_alternative<MovImm>(instr)
                         || holds_alternative<InitVar>(instr) || holds_alternative<InitVarF>(instr)
                         || (isComputation(instr) && !holds_alternative<Div>(instr) && !holds_alternative<Mod>(instr));
                VReg dst = pure ? ops.writes[0].first : -1;
                if (!pure || live.count(dst) || taken.count(dst)) {
                    step(live, ops);
                    continue;
                }
                // A variable keeps its declaration, which places its home.
                if (auto* i = get_if<InitVar>(&instr)) instr = DeclVar{i->dst, i->type};
                else if (auto* f = get_if<InitVarF>(&instr)) instr = DeclVar{f->dst, f->type};
                else dead[k] = 1;
                live.erase(dst);
                removed = true;
            }
            size_t kept = 0;
            for (size_t k = 0; k < instrs.size(); k++)
                if (!dead[k]) {
                    if (kept != k) instrs[kept] = move(instrs[k]);
                    kept++;
                }
            instrs.resize(kept, VInstr{});
            liveIn[b] = move(live);
        }
    }
}

static void renameReads(VInstr& instr, const map<VReg, VReg>& to)
{
    auto r = [&](VReg& v) {
        if (auto it = to.find(v); it != to.end()) v = it->second;
    };
    visit([&](auto& i) {
        if constexpr (requires { i.src = 0; }) r(i.src);
        if constexpr (requires { i.lhs; i.rhs; }) { r(i.lhs); r(i.rhs); }
        if constexpr (requires { i.lo; i.hi; }) { r(i.lo); r(i.hi); }
        if constexpr (requires { i.base; }) r(i.base);
        if constexpr (requires { i.idx; }) r(i.idx);
        if constexpr (requires { i.ptr; }) r(i.ptr);
        if constexpr (requires { i.cond; }) r(i.cond);
        if constexpr (requires { i.args; }) for (VReg& a : i.args) r(a);
        if constexpr (requires { i.rets; }) for (VReg& v : i.rets) r(v);
        if constexpr (requires { i.callee; }) { if (i.callee) r(*i.callee); }
    }, instr);
}

// A parameter holds a value from the entry, as if defined there.
static map<VReg, int> valueDefs(const VFunc& func)
{
    map<VReg, int> defs = defCounts(func);
    for (auto& [v, t] : func.params) defs[v]++;
    return defs;
} // LCOV_EXCL_LINE

void eliminateCommonExprs(VFunc& func)
{
    map<VReg, int> defs = valueDefs(func);
    set<VReg> taken = addrTakenLocals(func);
    map<pair<VRegType, long long>, long long> imms;
    map<VReg, long long> immOf;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* m = get_if<MovImm>(&instr); m && defs[m->dst] == 1)
                immOf[m->dst] = imms.try_emplace({m->type, m->value}, -(long long)imms.size() - 1).first->second;
    auto val = [&](VReg v) -> long long {
        auto it = immOf.find(v);
        return it != immOf.end() ? it->second : v;
    };

    map<VReg, VReg> same;
    for (auto& b : func.blocks) {
        map<vector<long long>, pair<VReg, vector<VReg>>> seen;  // key -> (value, operands)
        for (size_t k = 0; k < b.instrs.size(); ) {
            VInstr& instr = b.instrs[k];
            renameReads(instr, same);
            VOperands ops = operandsOf(instr);
            optional<vector<long long>> key = exprKey(instr, val);
            if (key && defs[ops.writes[0].first] == 1
                    && none_of(ops.reads.begin(), ops.reads.end(), [&](VReg v) { return taken.count(v); })) {
                if (auto it = seen.find(*key); it != seen.end()) {
                    same[ops.writes[0].first] = it->second.first;
                    b.instrs.erase(b.instrs.begin() + k);
                    continue;
                }
                seen[*key] = {ops.writes[0].first, ops.reads};
            }
            for (auto& [w, t] : ops.writes)
                erase_if(seen, [&](auto& e) { auto& rs = e.second.second; return find(rs.begin(), rs.end(), w) != rs.end(); });
            k++;
        }
    }
    if (same.empty()) return;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) renameReads(instr, same);
}

void hoistInvariants(VFunc& func)
{
    func.linkBlocks();
    map<VReg, int> defs = valueDefs(func);
    set<VReg> taken = addrTakenLocals(func);
    VReg next = nextVReg(func);
    map<VReg, int> reads;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (VReg v : operandsOf(instr).reads) reads[v]++;
    vector<pair<size_t, size_t>> loops;  // (first block, the one jumping back to it)
    for (size_t b = 0; b < func.blocks.size(); b++)
        for (int s : func.blocks[b].succs)
            if ((size_t)s <= b) loops.push_back({s, b});
    sort(loops.begin(), loops.end(), [](auto& x, auto& y) { return x.second - x.first < y.second - y.first; });

    for (auto [first, last] : loops) {
        if (first == 0) continue;
        auto inside = [&](int s) { return (size_t)s >= first && (size_t)s <= last; };
        size_t pre = first - 1;
        // What is computed before the loop must be computed only on the way into it.
        auto& preSuccs = func.blocks[pre].succs;
        if (preSuccs.empty() || !all_of(preSuccs.begin(), preSuccs.end(), inside)) continue;
        bool entered = true;
        for (size_t b = 0; b < func.blocks.size() && entered; b++)
            if (b != pre && !inside(b))
                for (int s : func.blocks[b].succs)
                    if (inside(s) && (size_t)s != first) entered = false;
        if (!entered) continue;

        set<VReg> written;
        auto findWritten = [&] {
            written.clear();
            for (size_t b = first; b <= last; b++)
                for (auto& instr : func.blocks[b].instrs)
                    for (auto& [v, t] : operandsOf(instr).writes) written.insert(v);
        };
        findWritten();

        vector<VInstr> hoisted;
        auto hoist = [&] {
            for (bool moved = true; moved; ) {
                moved = false;
                for (size_t b = first; b <= last; b++) {
                    auto& instrs = func.blocks[b].instrs;
                    for (size_t k = 0; k < instrs.size(); ) {
                        VOperands ops = operandsOf(instrs[k]);
                        // A division may trap on a path the loop never takes.
                        // A constant goes too, so what is computed from it may.
                        bool invariant = !holds_alternative<Div>(instrs[k]) && !holds_alternative<Mod>(instrs[k])
                            && (holds_alternative<MovImm>(instrs[k]) || isComputation(instrs[k]))
                            && defs[ops.writes[0].first] == 1
                            && none_of(ops.reads.begin(), ops.reads.end(),
                                       [&](VReg v) { return written.count(v) || taken.count(v); });
                        if (!invariant) { k++; continue; }
                        hoisted.push_back(move(instrs[k]));
                        instrs.erase(instrs.begin() + k);
                        written.erase(ops.writes[0].first);
                        moved = true;
                    }
                }
            }
            auto& preInstrs = func.blocks[pre].instrs;
            auto at = !preInstrs.empty() && endsBlock(preInstrs.back()) ? preInstrs.end() - 1 : preInstrs.end();
            preInstrs.insert(at, make_move_iterator(hoisted.begin()), make_move_iterator(hoisted.end()));
            hoisted.clear();
        };
        hoist();
        // An element's base made from what the loop does not change, now
        // that what is computed from such is known.
        set<VReg> variant = written;
        variant.insert(taken.begin(), taken.end());
        if (splitInvariantIndexes(func, first, last, variant, defs, reads, next)) {
            findWritten();
            hoist();
        }
    }
}

void deferFrame(VFunc& func)
{
    func.linkBlocks();
    auto calls = [](const VBlock& b) {
        return any_of(b.instrs.begin(), b.instrs.end(), [](const VInstr& i) {
            return holds_alternative<CallC>(i) || holds_alternative<CallPln>(i) || holds_alternative<CallSys>(i);
        });
    };
    if (func.blocks.size() < 3 || none_of(func.blocks.begin(), func.blocks.end(), calls) || calls(func.blocks[0]))
        return;
    auto& succs = func.blocks[0].succs;
    if (succs.size() != 2 || succs[0] == succs[1]) return;
    vector<int> preds(func.blocks.size());
    for (auto& b : func.blocks)
        for (int s : b.succs) preds[s]++;
    int exit = -1, rest = -1;
    for (int k = 0; k < 2 && exit < 0; k++) {
        const VBlock& e = func.blocks[succs[k]];
        if (!e.instrs.empty() && holds_alternative<RetPln>(e.instrs.back()) && !calls(e)
                && preds[succs[k]] == 1 && preds[succs[1 - k]] == 1) {
            exit = succs[k];
            rest = succs[1 - k];
        }
    }
    if (exit < 0) return;
    set<VReg> taken = addrTakenLocals(func);
    for (auto& [v, t] : func.params)
        if (taken.count(v)) return;

    // The parameters the rest reads are copied where it starts, so in the
    // entry and the exit they stay in their argument registers.
    VReg next = 0;
    for (auto& [v, t] : func.params) next = max(next, v + 1);
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            VOperands ops = operandsOf(instr);
            for (auto& [v, t] : ops.writes) next = max(next, v + 1);
            for (VReg v : ops.reads) next = max(next, v + 1);
        }
    map<VReg, VReg> to;
    for (auto& [v, t] : func.params) to[v] = next++;
    set<VReg> used;
    auto r = [&](VReg& v) {
        if (auto it = to.find(v); it != to.end()) {
            used.insert(it->first);
            v = it->second;
        }
    };
    for (int b = 1; b < (int)func.blocks.size(); b++) {
        if (b == exit) continue;
        for (auto& instr : func.blocks[b].instrs)
            visit([&](auto& i) {
                if constexpr (requires { i.dst = 0; }) r(i.dst);
                if constexpr (requires { i.src = 0; }) r(i.src);
                if constexpr (requires { i.lhs; i.rhs; }) { r(i.lhs); r(i.rhs); }
                if constexpr (requires { i.lo; i.hi; }) { r(i.lo); r(i.hi); }
                if constexpr (requires { i.base; }) r(i.base);
                if constexpr (requires { i.idx; }) r(i.idx);
                if constexpr (requires { i.ptr; }) r(i.ptr);
                if constexpr (requires { i.local; }) r(i.local);
                if constexpr (requires { i.cond; }) r(i.cond);
                if constexpr (requires { i.args; }) for (VReg& a : i.args) r(a);
                if constexpr (requires { i.dsts; }) for (VReg& d : i.dsts) r(d);
                if constexpr (requires { i.rets; }) for (VReg& v : i.rets) r(v);
                if constexpr (requires { i.expiredVars; }) for (VReg& v : i.expiredVars) r(v);
                if constexpr (requires { i.callee; }) { if (i.callee) r(*i.callee); }
            }, instr);
    }
    vector<VInstr> copies;
    for (auto& [v, t] : func.params)
        if (used.count(v)) copies.push_back(Copy{to[v], v, t});
    auto& instrs = func.blocks[rest].instrs;
    instrs.insert(instrs.begin(), copies.begin(), copies.end());
    func.framedFrom = rest;
    func.quickExit = exit;
}

void straightenJumps(VFunc& func)
{
    auto labelOf = [](VInstr& instr) -> string* {
        if (auto* j = get_if<Jmp>(&instr)) return &j->label;
        if (auto* c = get_if<CondJmp>(&instr)) return &c->label;
        if (auto* c = get_if<CmpJmp>(&instr)) return &c->label;
        return nullptr;
    };
    auto& blocks = func.blocks;
    map<string, size_t> at;
    for (size_t b = 0; b < blocks.size(); b++)
        if (!blocks[b].label.empty()) at[blocks[b].label] = b;
    // A block that does nothing but jump: a scope's markers emit nothing, and
    // with no variables ending it frees no stack slot either.
    auto onlyJmp = [&](size_t b) -> Jmp* {
        if (b == 0 || b >= blocks.size() || blocks[b].instrs.empty()) return nullptr;
        auto& instrs = blocks[b].instrs;
        for (size_t k = 0; k + 1 < instrs.size(); k++) {
            auto* l = get_if<BlockLeave>(&instrs[k]);
            if (!holds_alternative<BlockEnter>(instrs[k]) && (!l || !l->expiredVars.empty())) return nullptr;
        }
        return get_if<Jmp>(&instrs.back());
    };
    map<string, int> refs;
    for (auto& blk : blocks) {
        string* l = blk.instrs.empty() ? nullptr : labelOf(blk.instrs.back());
        if (!l) continue;
        // A cycle of jumps only would run forever as written; it stays.
        for (size_t n = 0; n < blocks.size(); n++) {
            Jmp* j = onlyJmp(at.at(*l));
            if (!j || j->label == *l) break;
            *l = j->label;
        }
        refs[*l]++;
    }
    // A conditional jump over a block that only jumps goes there itself, negated.
    for (size_t b = 0; b + 2 < blocks.size(); b++) {
        if (blocks[b].instrs.empty()) continue;
        VInstr& last = blocks[b].instrs.back();
        auto* c = get_if<CondJmp>(&last);
        auto* cj = get_if<CmpJmp>(&last);
        if (!c && !cj) continue;
        Jmp* over = onlyJmp(b + 1);
        string& label = *labelOf(last);
        if (!over || (!blocks[b + 1].label.empty() && refs[blocks[b + 1].label]) || blocks[b + 2].label != label)
            continue;
        if (c) c->jumpIfZero = !c->jumpIfZero;
        else cj->jumpIfFalse = !cj->jumpIfFalse;
        refs[label]--;
        label = over->label;
        blocks.erase(blocks.begin() + b + 1);
    }
    for (size_t b = 0; b + 1 < blocks.size(); b++) {
        auto* j = blocks[b].instrs.empty() ? nullptr : get_if<Jmp>(&blocks[b].instrs.back());
        if (j && blocks[b + 1].label == j->label) blocks[b].instrs.pop_back();
    }
    func.linkBlocks();
}

void fuseMemUpdates(VFunc& func)
{
    map<VReg, int> reads;
    set<VReg> frameAddrs;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            for (VReg v : operandsOf(instr).reads) reads[v]++;
            if (auto* f = get_if<FrameAddr>(&instr)) frameAddrs.insert(f->dst);
        }
    struct Place { VReg ptr, idx; int scale, offset; VRegType type; };
    auto stored = [](const VInstr& i) -> optional<pair<Place, VReg>> {
        if (auto* s = get_if<DerefStore>(&i)) return {{{s->ptr, -1, 1, s->offset, s->type}, s->src}};
        if (auto* s = get_if<DerefStoreIdx>(&i)) return {{{s->base, s->idx, s->scale, s->offset, s->type}, s->src}};
        return nullopt;
    };
    auto loaded = [](const VInstr& i) -> optional<pair<Place, VReg>> {
        if (auto* l = get_if<DerefLoad>(&i)) return {{{l->ptr, -1, 1, l->offset, l->type}, l->dst}};
        if (auto* l = get_if<DerefLoadIdx>(&i)) return {{{l->base, l->idx, l->scale, l->offset, l->type}, l->dst}};
        return nullopt;
    };
    auto writesMemory = [](const VInstr& i) {
        return holds_alternative<DerefStore>(i) || holds_alternative<DerefStoreIdx>(i) || holds_alternative<DerefUpdate>(i)
            || holds_alternative<CallC>(i) || holds_alternative<CallPln>(i) || holds_alternative<CallSys>(i);
    };
    for (auto& b : func.blocks) {
        auto& instrs = b.instrs;
        // The latest instruction before k writing v, or -1.
        auto writer = [&](VReg v, size_t k) -> long {
            while (k-- > 0)
                for (auto& [w, t] : operandsOf(instrs[k]).writes)
                    if (w == v) return (long)k;
            return -1;
        };
        auto writes = [&](VReg v, size_t from, size_t to) {
            return v >= 0 && writer(v, to) >= (long)from;
        };
        for (size_t k3 = 0; k3 < instrs.size(); k3++) {
            auto st = stored(instrs[k3]);
            if (!st || !isIntType(st->first.type) || reads[st->second] != 1 || frameAddrs.count(st->first.ptr)) continue;
            Place at = st->first;
            long k2 = writer(st->second, k3);
            if (k2 < 0) continue;
            optional<UpdateOp> op;
            VReg lhs, rhs;
            visit([&](auto& i) {
                using T = decay_t<decltype(i)>;
                if constexpr (is_same_v<T, Add> || is_same_v<T, Sub> || is_same_v<T, BitAnd>
                              || is_same_v<T, BitOr> || is_same_v<T, BitXor>) {
                    if (i.type != at.type) return;
                    op = is_same_v<T, Add> ? UpdateOp::Add : is_same_v<T, Sub> ? UpdateOp::Sub
                       : is_same_v<T, BitAnd> ? UpdateOp::And : is_same_v<T, BitOr> ? UpdateOp::Or : UpdateOp::Xor;
                    lhs = i.lhs;
                    rhs = i.rhs;
                }
            }, instrs[k2]);
            if (!op) continue;
            // Which operand is the place's value: the left one of a subtraction.
            for (int side = 0; side < (*op == UpdateOp::Sub ? 1 : 2); side++) {
                VReg t = side ? rhs : lhs, v = side ? lhs : rhs;
                if (t == v || reads[t] != 1) continue;
                long k1 = writer(t, k2);
                if (k1 < 0) continue;
                auto ld = loaded(instrs[k1]);
                if (!ld || ld->first.ptr != at.ptr || ld->first.idx != at.idx || ld->first.scale != at.scale
                        || ld->first.offset != at.offset || ld->first.type != at.type)
                    continue;
                bool apart = writes(v, k2, k3) || writes(at.ptr, k1, k3) || writes(at.idx, k1, k3);
                for (size_t i = k1 + 1; i < k3 && !apart; i++) apart = writesMemory(instrs[i]);
                if (apart) continue;
                instrs[k3] = DerefUpdate{at.ptr, at.idx, at.scale, at.offset, v, *op, at.type};
                instrs.erase(instrs.begin() + k2);
                instrs.erase(instrs.begin() + k1);
                k3 -= 2;
                break;
            }
        }
    }
}

void selectMoves(VFunc& func)
{
    map<string, int> jumpsTo;
    map<VReg, int> reads;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            visit([&](auto& i) {
                if constexpr (requires { i.label; }) jumpsTo[i.label]++;
            }, instr);
            for (VReg v : operandsOf(instr).reads) reads[v]++;
        }
    auto onlyFrom = [&](size_t b, const string& label) {
        return b < func.blocks.size() && func.blocks[b].label == label && jumpsTo[label] == 1;
    };
    // A side that moves one value into a variable, the constant it moves made
    // there; nothing else it does emits code.
    auto sideMove = [&](size_t b, bool endsWithJmp) -> const Mov* {
        if (b >= func.blocks.size()) return nullptr;
        auto& instrs = func.blocks[b].instrs;
        const Mov* mov = nullptr;
        set<VReg> consts;
        for (size_t k = 0; k < instrs.size(); k++) {
            const VInstr& instr = instrs[k];
            if (endsWithJmp && k + 1 == instrs.size()) {
                if (!holds_alternative<Jmp>(instr)) return nullptr;
            } else if (auto* m = get_if<MovImm>(&instr); m && reads[m->dst] == 1) {
                consts.insert(m->dst);
            } else if (auto* m = get_if<Mov>(&instr); m && !mov && isIntType(m->type)) {
                mov = m;
            } else if (holds_alternative<BlockEnter>(instr)) {
            } else if (auto* l = get_if<BlockLeave>(&instr); !l || !l->expiredVars.empty()) {
                return nullptr;
            }
        }
        if (endsWithJmp && (instrs.empty() || !holds_alternative<Jmp>(instrs.back()))) return nullptr;
        for (VReg c : consts)
            if (!mov || mov->src != c) return nullptr;
        return mov;
    };
    static const map<string, string> negated = {
        {"<", ">="}, {"<=", ">"}, {">", "<="}, {">=", "<"}, {"==", "!="}, {"!=", "=="} };
    // The side's instructions with its move made conditional, its jump left out.
    auto conditional = [](vector<VInstr>& to, vector<VInstr>& side, const CmpJmp& cj, const string& op) {
        for (auto& instr : side) {
            if (holds_alternative<Jmp>(instr)) continue;
            if (auto* m = get_if<Mov>(&instr))
                to.push_back(CMov{m->dst, m->src, op, cj.lhs, cj.rhs, cj.type, m->type}); // LCOV_EXCL_BR_LINE
            else
                to.push_back(move(instr));
        }
    };

    for (size_t b = 0; b < func.blocks.size(); b++) {
        for (;;) {
            auto& instrs = func.blocks[b].instrs;
            auto* cj = instrs.empty() ? nullptr : get_if<CmpJmp>(&instrs.back());
            if (!cj || !isIntType(cj->type) || cj->test) break;
            CmpJmp jump = *cj;
            // The side right after the jump runs when it is not taken.
            string fallOp = jump.jumpIfFalse ? jump.op : negated.at(jump.op);
            vector<VInstr> merged(instrs.begin(), instrs.end() - 1);
            size_t last;
            bool falls = b + 1 < func.blocks.size() && func.blocks[b + 1].label.empty();
            if (!falls) break;
            if (sideMove(b + 1, false) && onlyFrom(b + 2, jump.label)) {
                conditional(merged, func.blocks[b + 1].instrs, jump, fallOp);
                last = b + 2;
            } else if (const Mov* then = sideMove(b + 1, true)) {
                const string& end = get<Jmp>(func.blocks[b + 1].instrs.back()).label;
                const Mov* other = onlyFrom(b + 2, jump.label) ? sideMove(b + 2, false) : nullptr;
                // The other side's move comes first, so it must not change what
                // the comparison and this side read.
                VReg x = then->dst;
                if (!other || other->dst != x || other->type != then->type || !onlyFrom(b + 3, end)
                        || x == then->src || x == jump.lhs || x == jump.rhs)
                    break;
                for (auto& instr : func.blocks[b + 2].instrs) merged.push_back(move(instr));
                conditional(merged, func.blocks[b + 1].instrs, jump, fallOp);
                last = b + 3;
            } else {
                break;
            }
            for (auto& instr : func.blocks[last].instrs) merged.push_back(move(instr));
            func.blocks[b].instrs = move(merged);
            func.blocks.erase(func.blocks.begin() + b + 1, func.blocks.begin() + last + 1);
        }
    }
    func.linkBlocks();
} // LCOV_EXCL_BR_LINE
