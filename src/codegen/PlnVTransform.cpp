/// Transforms of VProg.
///
/// @file PlnVTransform.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransform.h"
#include <algorithm>
#include <map>
#include <set>

using namespace std;

void transformFunc(VFunc& func, const PlnTarget& target)
{
    expandMathCalls(func, target);
    expandCopies(func, target);
    foldAddrOffsets(func);
    forwardFrameStores(func);
    removeDeadDefs(func);
    fuseCmpJmps(func);
    rematFrameAddrs(func);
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

void removeDeadDefs(VFunc& func)
{
    for (bool changed = true; changed; ) {
        changed = false;
        set<VReg> read;
        for (auto& b : func.blocks)
            for (auto& instr : b.instrs)
                for (VReg v : operandsOf(instr).reads) read.insert(v);
        for (auto& b : func.blocks) {
            size_t before = b.instrs.size();
            b.instrs.erase(remove_if(b.instrs.begin(), b.instrs.end(), [&](const VInstr& instr) {
                if (auto* c = get_if<Copy>(&instr)) return !read.count(c->dst);
                if (auto* p = get_if<PackF32x2>(&instr)) return !read.count(p->dst);
                return false;
            }), b.instrs.end());
            changed |= b.instrs.size() != before;
        }
    }
}
