/// Index arithmetic of element accesses: constants into the displacement, the
/// part a loop does not change into the base.
///
/// @file PlnVIndex.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransform.h"
#include <algorithm>
#include <climits>
#include <map>
#include <optional>
#include <set>

using namespace std;

namespace {

// The index, scale and displacement of an element access, to rewrite in place.
struct Access { VReg* base; VReg* idx; int scale; int* offset; };

optional<Access> accessOf(VInstr& instr)
{
    if (auto* l = get_if<DerefLoadIdx>(&instr)) return Access{&l->base, &l->idx, l->scale, &l->offset};
    if (auto* s = get_if<DerefStoreIdx>(&instr)) return Access{&s->base, &s->idx, s->scale, &s->offset};
    if (auto* c = get_if<CalcAddrIdx>(&instr)) return Access{&c->base, &c->idx, c->scale, &c->offset};
    return nullopt;
}

// An index arithmetic may be redone in 64 bits: it is 64 bits wide, or signed,
// taken not to leave its range.
bool reassociates(VRegType t) { return intWidth(t) == 8 || isSignedInt(t); }

// Where the VRegs of blocks first to last are defined: their block and
// position; count is how many times each VReg of the function is.
struct Defs {
    const map<VReg, int>& count;
    map<VReg, pair<size_t, size_t>> at;
    Defs(const VFunc& func, const map<VReg, int>& count, size_t first, size_t last) : count(count) {
        for (size_t b = first; b <= last; b++)
            for (size_t k = 0; k < func.blocks[b].instrs.size(); k++)
                for (auto& [v, t] : operandsOf(func.blocks[b].instrs[k]).writes) at[v] = {b, k};
    }
    bool once(VReg v) const { auto c = count.find(v); return c != count.end() && c->second == 1; }
    // The instruction defining v, when v is defined once in block b before k.
    const VInstr* before(const VFunc& func, VReg v, size_t b, size_t k) const {
        auto a = at.find(v);
        if (!once(v) || a == at.end()) return nullptr;
        if (a->second.first != b || a->second.second >= k) return nullptr;
        return &func.blocks[b].instrs[a->second.second];
    }
};

// Whether nothing in block b from position from up to k writes v.
bool unchanged(const VFunc& func, VReg v, size_t b, size_t from, size_t k)
{
    for (size_t i = from; i < k; i++)
        for (auto& [w, t] : operandsOf(func.blocks[b].instrs[i]).writes)
            if (w == v) return false;
    return true;
}

// The index arithmetic idx = lhs + rhs (rhs negated for a subtraction) in the
// index's type, seen through a widening of a narrower index.
struct Sum { VReg dst; VReg lhs; VReg rhs; bool negate; VRegType type; size_t at; };

optional<Sum> sumOf(const VFunc& func, const Defs& defs, VReg idx, size_t b, size_t k)
{
    const VInstr* d = defs.before(func, idx, b, k);
    if (!d) return nullopt;
    if (auto* c = get_if<Convert>(d)) {
        if (!isSignedInt(c->from) || intWidth(c->from) == 8 || c->to != VRegType::Int64) return nullopt;
        d = defs.before(func, c->src, b, k);
        if (!d) return nullopt;
    }
    if (auto* a = get_if<Add>(d); a && reassociates(a->type))
        return Sum{a->dst, a->lhs, a->rhs, false, a->type, defs.at.at(a->dst).second};
    if (auto* s = get_if<Sub>(d); s && reassociates(s->type))
        return Sum{s->dst, s->lhs, s->rhs, true, s->type, defs.at.at(s->dst).second};
    return nullopt;
}

// Instructions to insert into a block, each before a position of it as it
// was scanned: the positions found meanwhile stay valid.
struct Inserts {
    vector<pair<size_t, VInstr>> at;
    void apply(vector<VInstr>& instrs) {
        if (at.empty()) return;
        vector<VInstr> out;
        size_t n = 0;
        for (size_t k = 0; k < instrs.size(); k++) {
            for (; n < at.size() && at[n].first == k; n++) out.push_back(move(at[n].second));
            out.push_back(move(instrs[k]));
        }
        instrs = move(out);
        at.clear();
    }
};

// v widened to 64 bits as the access at position k reads it.
VReg widened(VReg v, VRegType t, Inserts& ins, size_t k, VReg& next)
{
    if (intWidth(t) == 8) return v;
    VReg w = next++;
    ins.at.push_back({k, Convert{w, v, t, VRegType::Int64}});
    return w;
}

} // namespace

VReg nextVReg(const VFunc& func)
{
    VReg next = 0;
    for (auto& [v, t] : func.params) next = max(next, v + 1);
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            VOperands ops = operandsOf(instr);
            for (auto& [v, t] : ops.writes) next = max(next, v + 1);
            for (VReg v : ops.reads) next = max(next, v + 1);
        }
    return next;
}

void foldIndexOffsets(VFunc& func)
{
    map<VReg, long long> imm;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* m = get_if<MovImm>(&instr)) imm[m->dst] = m->value;
    if (func.blocks.empty()) return;
    map<VReg, int> count;
    for (auto& [v, t] : func.params) count[v]++;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (auto& [v, t] : operandsOf(instr).writes) count[v]++;
    Defs defs(func, count, 0, func.blocks.size() - 1);
    VReg next = nextVReg(func);

    Inserts ins;
    for (size_t b = 0; b < func.blocks.size(); b++) {
        auto& instrs = func.blocks[b].instrs;
        for (size_t k = 0; k < instrs.size(); k++) {
            auto acc = accessOf(instrs[k]);
            if (!acc) continue;
            auto sum = sumOf(func, defs, *acc->idx, b, k);
            if (!sum) continue;
            VReg var = sum->lhs, cst = sum->rhs;
            if (!sum->negate && !imm.count(cst) && imm.count(var) && defs.once(var)) swap(var, cst);
            if (!imm.count(cst) || !defs.once(cst) || !unchanged(func, var, b, sum->at, k)) continue;
            long long c = imm[cst];
            if (c < INT_MIN || c > INT_MAX) continue;
            long long disp = *acc->offset + (sum->negate ? -c : c) * (long long)acc->scale;
            if (disp < INT_MIN || disp > INT_MAX) continue;
            *acc->idx = widened(var, sum->type, ins, k, next);
            *acc->offset = (int)disp;
        }
        ins.apply(instrs);
    }
}

bool splitInvariantIndexes(VFunc& func, size_t first, size_t last, const set<VReg>& variant,
                           map<VReg, int>& defCount, map<VReg, int>& reads, VReg& next)
{
    Defs defs(func, defCount, first, last);
    auto invariant = [&](VReg v) { return !variant.count(v); };
    struct Split { size_t b, k; Sum sum; VReg p, j; };
    vector<Split> found;
    map<VReg, int> accesses;  // an index -> the accesses found to split by it
    for (size_t b = first; b <= last; b++) {
        auto& instrs = func.blocks[b].instrs;
        for (size_t k = 0; k < instrs.size(); k++) {
            auto acc = accessOf(instrs[k]);
            if (!acc || !invariant(*acc->base)) continue;
            auto sum = sumOf(func, defs, *acc->idx, b, k);
            if (!sum || sum->negate) continue;
            VReg p = sum->lhs, j = sum->rhs;
            if (!invariant(p)) swap(p, j);
            if (!invariant(p) || invariant(j) || !unchanged(func, j, b, sum->at, k)) continue;
            found.push_back({b, k, *sum, p, j});
            accesses[*acc->idx]++;
        }
    }
    if (found.empty()) return false;

    // A sum read by anything else stays: the base would be one more value
    // kept across the loop, where registers are short.
    bool split = false;
    Inserts ins;
    struct Unread { size_t b; VReg idx; VReg sum; };  // an index no longer read, and its sum
    vector<Unread> unread;
    for (size_t n = 0; n < found.size(); n++) {
        auto& f = found[n];
        auto acc = accessOf(func.blocks[f.b].instrs[f.k]);
        VReg idx = *acc->idx;
        bool sole = reads[idx] == accesses[idx] && (idx == f.sum.dst || reads[f.sum.dst] == 1);
        if (sole) {
            VReg pw = widened(f.p, f.sum.type, ins, f.k, next);
            VReg row = next++;
            ins.at.push_back({f.k, CalcAddrIdx{row, *acc->base, pw, acc->scale, 0}});
            *acc->base = row;
            *acc->idx = widened(f.j, f.sum.type, ins, f.k, next);
            for (VReg v : {pw, row, *acc->idx}) {
                defCount[v] = 1;
                reads[v]++;
            }
            if (pw != f.p) reads[f.p]++;
            if (*acc->idx != f.j) reads[f.j]++;
            if (--reads[idx] == 0) unread.push_back({f.b, idx, f.sum.dst});
            split = true;
        }
        if (n + 1 == found.size() || found[n + 1].b != f.b) ins.apply(func.blocks[f.b].instrs);
    }
    // The sums the split left unread go, as removing dead code would: the
    // index, then the sum it widened when nothing else reads that.
    auto drop = [&](size_t b, VReg v) {
        auto& instrs = func.blocks[b].instrs;
        auto it = find_if(instrs.begin(), instrs.end(), [&](const VInstr& i) {
            auto w = operandsOf(i).writes;
            return w.size() == 1 && w[0].first == v;
        });
        if (it == instrs.end()) return;  // LCOV_EXCL_LINE -- a sum is defined in its access's block
        for (VReg r : operandsOf(*it).reads) reads[r]--;
        instrs.erase(it);
    };
    for (auto& u : unread) {
        drop(u.b, u.idx);
        if (u.sum != u.idx && reads[u.sum] == 0) drop(u.b, u.sum);
    }
    return split;
}
