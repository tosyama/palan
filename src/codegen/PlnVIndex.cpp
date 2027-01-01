/// Index arithmetic of element accesses: constants into the displacement, the
/// part a loop does not change into the base, an element stored one iteration
/// and loaded the next carried in a register.
///
/// @file PlnVIndex.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransformInternal.h"
#include <algorithm>
#include <climits>
#include <cstdint>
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

void carryStoredElements(VFunc& func)
{
    func.linkBlocks();
    set<VReg> taken = addrTakenLocals(func);
    map<VReg, int> defs = defCounts(func);
    VReg next = nextVReg(func);
    auto& blocks = func.blocks;
    map<VReg, VRegType> types;
    for (auto& [v, t] : func.params) types[v] = t;
    for (auto& blk : blocks)
        for (auto& i : blk.instrs)
            for (auto& [v, t] : operandsOf(i).writes) types[v] = t;
    for (size_t last = 0; last < blocks.size(); last++) {
        size_t first = SIZE_MAX;
        for (int s : blocks[last].succs)
            if ((size_t)s <= last) first = s;
        if (first == SIZE_MAX || first == 0) continue;
        auto inside = [&](size_t b) { return b >= first && b <= last; };
        size_t pre = first - 1;
        if (blocks[pre].succs.size() != 1 || (size_t)blocks[pre].succs[0] != first) continue;
        // A block every iteration runs: none bypasses it from first to last.
        auto everyIteration = [&](size_t blk) {
            if (blk == first || blk == last) return true;
            vector<char> seen(blocks.size(), 0);
            vector<size_t> work = {first};
            seen[first] = 1;
            while (!work.empty()) {
                size_t b = work.back(); work.pop_back();
                if (b == last) return false;
                for (int s : blocks[b].succs)
                    if (inside(s) && (size_t)s != blk && (size_t)s > b && !seen[s]) { seen[s] = 1; work.push_back(s); }
            }
            return true;
        };

        DerefStoreIdx* store = nullptr;
        size_t storeBlk = 0, storeAt = 0;
        bool alone = true;
        map<VReg, vector<pair<size_t, size_t>>> writes;  // in the loop
        for (size_t b = first; b <= last && alone; b++)
            for (size_t k = 0; k < blocks[b].instrs.size() && alone; k++) {
                VInstr& i = blocks[b].instrs[k];
                for (auto& [v, t] : operandsOf(i).writes) writes[v].push_back({b, k});
                if (auto* s = get_if<DerefStoreIdx>(&i)) {
                    if (store) alone = false;
                    store = s; storeBlk = b; storeAt = k;
                }
                else if (holds_alternative<DerefStore>(i) || holds_alternative<DerefUpdate>(i) || holds_alternative<PackStore>(i)
                         || holds_alternative<CallC>(i) || holds_alternative<CallPln>(i) || holds_alternative<CallSys>(i))
                    alone = false;
            }
        if (!alone || !store || writes.count(store->base) || taken.count(store->base) || !everyIteration(storeBlk))
            continue;
        // Only the back edge goes backward, so the blocks run in their order;
        // the loop is entered only from pre.
        bool plain = true;
        for (size_t b = 0; b < blocks.size() && plain; b++)
            for (int s : blocks[b].succs) {
                if (inside(b) && (size_t)s <= b && !(b == last && (size_t)s == first)) plain = false;
                if (!inside(b) && b != pre && inside(s)) plain = false;
            }
        if (!plain) continue;

        // An index, always 64 bits wide: j, or j widened from a signed integer
        // once an iteration; the place it reads j.
        using Pos = pair<size_t, size_t>;
        struct Index { VReg j; optional<Convert> widen; Pos at; };
        auto indexOf = [&](VReg v, Pos use) -> optional<Index> {
            if (defs[v] == 1 && writes.count(v)) {
                Pos at = writes[v][0];
                auto* c = get_if<Convert>(&blocks[at.first].instrs[at.second]);
                if (!c || !isSignedInt(c->from)) return nullopt;
                return Index{c->src, *c, at};
            }
            return Index{v, nullopt, use};
        };
        Pos storePos{storeBlk, storeAt};
        auto storeIdx = indexOf(store->idx, storePos);
        if (!storeIdx) continue;
        VReg j = storeIdx->j;
        // j stepped by a constant once an iteration.
        auto jw = writes.find(j);
        if (jw == writes.end() || jw->second.size() != 1 || taken.count(j)) continue;
        Pos stepAt = jw->second[0];
        auto* stepMov = get_if<Mov>(&blocks[stepAt.first].instrs[stepAt.second]);
        if (!stepMov || !everyIteration(stepAt.first)) continue;
        optional<long long> step;
        VReg sum = stepMov->src;
        if (auto sw = writes.find(sum); sw != writes.end() && sw->second.size() == 1 && defs[sum] == 1) {
            auto [b, k] = sw->second[0];
            VReg c = -1;
            long long sign = 1;
            if (auto* a = get_if<Add>(&blocks[b].instrs[k]); a && (a->lhs == j || a->rhs == j))
                c = a->lhs == j ? a->rhs : a->lhs;
            else if (auto* d = get_if<Sub>(&blocks[b].instrs[k]); d && d->lhs == j) {
                c = d->rhs;
                sign = -1;
            }
            for (auto& blk : blocks)
                for (auto& i : blk.instrs)
                    if (auto* m = get_if<MovImm>(&i); m && m->dst == c && defs[c] == 1) step = sign * m->value;
        }
        if (!step) continue;

        // The load of the element the previous iteration stored, before the
        // store in an iteration, its index read from j where the store's is
        // or with no step between.
        long long want = store->offset - *step * store->scale;
        if (want < INT_MIN || want > INT_MAX) continue;
        Pos loadPos{SIZE_MAX, 0};
        optional<Index> loadIdx;
        // Past a way out of the loop the first iteration may never load, and
        // the element may not exist.
        auto leaves = [&](size_t b) {
            auto& succs = blocks[b].succs;
            return succs.empty() || !all_of(succs.begin(), succs.end(), inside);
        };
        for (size_t b = first; b <= storeBlk && loadPos.first == SIZE_MAX; b++) {
            if (b > first && leaves(b - 1)) break;
            if (!everyIteration(b)) continue;
            for (size_t k = 0; k < blocks[b].instrs.size() && Pos{b, k} < storePos; k++) {
                auto* l = get_if<DerefLoadIdx>(&blocks[b].instrs[k]);
                if (!l || l->base != store->base || l->scale != store->scale || l->offset != want
                        || l->type != store->type)
                    continue;
                auto li = indexOf(l->idx, {b, k});
                if (!li || li->j != j) continue;
                Pos lo = min(li->at, storeIdx->at), hi = max(li->at, storeIdx->at);
                if (stepAt > lo && stepAt < hi) continue;
                loadPos = {b, k};
                loadIdx = li;
                break;
            }
        }
        if (loadPos.first == SIZE_MAX) continue;

        // j's value where the load's index reads it in the first iteration:
        // as it enters, stepped once when the step comes first.
        vector<VInstr> before;
        VReg j1 = j;
        VRegType jt = types[j];
        if (stepAt < loadIdx->at) {
            VReg c = next++;
            j1 = next++;
            before.push_back(MovImm{c, jt, *step});
            before.push_back(Add{j1, j, c, jt});
        }
        VReg idx1 = j1;
        if (loadIdx->widen) {
            idx1 = next++;
            before.push_back(Convert{idx1, j1, loadIdx->widen->from, loadIdx->widen->to});
        }
        VReg carry = next++;
        VInstr& loadInstr = blocks[loadPos.first].instrs[loadPos.second];
        before.push_back(DerefLoadIdx{carry, store->base, idx1, store->scale, (int)want, store->type});
        VReg src = store->src;
        VRegType type = store->type;
        loadInstr = Copy{get<DerefLoadIdx>(loadInstr).dst, carry, type};
        auto& storeInstrs = blocks[storeBlk].instrs;
        storeInstrs.insert(storeInstrs.begin() + storeAt + 1, Mov{carry, src, type});
        auto& preInstrs = blocks[pre].instrs;
        auto at = !preInstrs.empty() && endsBlock(preInstrs.back()) ? preInstrs.end() - 1 : preInstrs.end();
        preInstrs.insert(at, before.begin(), before.end());
        defs = defCounts(func);
    }
}

void useNonNegIndexes(VFunc& func)
{
    // What is not, so far: a VReg is at least 0 until one of its definitions
    // is found that may not be, then a value made from it is not either.
    set<VReg> notNonNeg = addrTakenLocals(func);
    for (auto& [v, t] : func.params) notNonNeg.insert(v);
    for (bool changed = true; changed; ) {
        changed = false;
        auto bad = [&](VReg v) { return notNonNeg.count(v) > 0; };
        for (auto& b : func.blocks)
            for (auto& instr : b.instrs) {
                bool ok;
                if (auto* m = get_if<MovImm>(&instr)) ok = m->type == VRegType::Int32 && m->value >= 0;
                else if (auto* i = get_if<InitVar>(&instr)) ok = i->type == VRegType::Int32 && i->imm >= 0;
                else if (auto* m = get_if<Mov>(&instr)) ok = m->type == VRegType::Int32 && !bad(m->src);
                else if (auto* c = get_if<Copy>(&instr)) ok = c->type == VRegType::Int32 && !bad(c->src);
                else if (auto* a = get_if<Add>(&instr)) ok = a->type == VRegType::Int32 && !bad(a->lhs) && !bad(a->rhs);
                else ok = false;
                if (ok) continue;
                for (auto& [v, t] : operandsOf(instr).writes)
                    if (notNonNeg.insert(v).second) changed = true;
            }
    }

    map<VReg, int> defs = defCounts(func);
    map<VReg, VReg> narrow;  // an int32 at least 0 widened to an index, by the widening
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* c = get_if<Convert>(&instr); c && c->from == VRegType::Int32 && c->to == VRegType::Int64
                    && !notNonNeg.count(c->src) && defs[c->dst] == 1)
                narrow[c->dst] = c->src;
    if (narrow.empty()) return;
    // The access reads the int32 itself where it still holds what was widened:
    // it is defined once, or the widening is earlier in the block and the
    // int32 is not written since.
    map<VReg, int> otherReads;
    for (auto& b : func.blocks) {
        set<VReg> fresh;
        for (auto& instr : b.instrs) {
            if (auto acc = accessOf(instr)) {
                auto n = narrow.find(*acc->idx);
                if (n != narrow.end() && (defs[n->second] == 1 || fresh.count(*acc->idx))) *acc->idx = n->second;
            }
            VOperands ops = operandsOf(instr);
            for (VReg v : ops.reads) otherReads[v]++;
            for (auto& [v, t] : ops.writes)
                erase_if(fresh, [&](VReg w) { return narrow.at(w) == v; });
            if (auto* c = get_if<Convert>(&instr); c && narrow.count(c->dst)) fresh.insert(c->dst);
        }
    }
    for (auto& b : func.blocks)
        erase_if(b.instrs, [&](const VInstr& instr) {
            auto* c = get_if<Convert>(&instr);
            return c && narrow.count(c->dst) && !otherReads.count(c->dst);
        });
}
