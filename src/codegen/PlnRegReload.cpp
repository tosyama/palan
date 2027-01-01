/// Register allocation: stack values a loop uses, kept in registers left free.
///
/// @file PlnRegReload.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnRegAllocInternal.h"
#include <algorithm>
#include <cmath>
#include <set>

using namespace std;

static void renameWrites(VInstr& instr, const map<VReg, VReg>& to)
{
    auto w = [&](VReg& v) {
        if (auto it = to.find(v); it != to.end()) v = it->second;
    };
    visit([&](auto& i) {
        if constexpr (requires { i.dst; }) w(i.dst);
        if constexpr (requires { i.dsts; }) for (VReg& v : i.dsts) w(v);
    }, instr);
}

void reloadBeforeLoops(VFunc& func, const PlnTarget& target, const vector<PhysReg>& regs,
                       const map<int, vector<char>>& loops, map<VReg, VRegMeta>& meta, RegMap& result,
                       const function<bool(int block, VReg)>& liveInto, BlockMoves& moves)
{
    int nb = func.blocks.size();
    vector<int> blockStart(nb + 1);
    for (int b = 0; b < nb; b++) blockStart[b + 1] = blockStart[b] + func.blocks[b].instrs.size();
    map<PhysReg, vector<VReg>> holders;
    for (auto& [v, loc] : result)
        if (!loc.isStack()) holders[loc.reg].push_back(v);
    VReg next = meta.empty() ? 0 : meta.rbegin()->first + 1;

    struct Loop {
        const vector<char>* body;
        int head, size, pre = -1, parent = -1, depth = 0;
        set<int> exits, sharedExits;  // shared: reached from outside the loop too
        // The instructions a register is to hold a value over: the loop's, the
        // one ending the block before it, and the first after it.
        vector<pair<int, int>> spans;
        set<PhysReg> clobbered;
        bool full = false;  // no register is left free over it
        bool inside(int b) const { return (*body)[b] != 0; }
    };
    vector<Loop> all;
    for (auto& [head, body] : loops) all.push_back({&body, head, (int)count(body.begin(), body.end(), 1)});
    stable_sort(all.begin(), all.end(), [](const Loop& a, const Loop& b) { return a.size < b.size; });
    vector<int> innermost(nb, -1);
    for (int l = (int)all.size() - 1; l >= 0; l--) {
        Loop& loop = all[l];
        for (int o = l + 1; loop.parent < 0 && o < (int)all.size(); o++)
            if (all[o].inside(loop.head)) loop.parent = o;
        loop.depth = loop.parent < 0 ? 1 : all[loop.parent].depth + 1;
        for (int b = 0; b < nb; b++) if (loop.inside(b)) innermost[b] = l;
    }

    // Each block's accesses of the values that went to the stack.
    struct Access { int count = 0; bool written = false; };
    vector<map<VReg, Access>> accesses(nb);
    for (int b = 0; b < nb; b++) {
        if (innermost[b] < 0) continue;
        auto onStack = [&](VReg v) {
            auto it = result.find(v);
            if (it == result.end() || !it->second.isStack() || it->second.inPlace()) return false;
            const VRegMeta& m = meta.at(v);
            return !m.addrTaken && !inXmm(m.type) && !isX87(m.type);
        };
        for (auto& instr : func.blocks[b].instrs) {
            VOperands ops = operandsOf(instr);
            for (VReg v : ops.reads) if (onStack(v)) accesses[b][v].count++;
            for (auto& [v, t] : ops.writes)
                if (onStack(v)) {
                    accesses[b][v].count++;
                    accesses[b][v].written = true;
                }
        }
    }

    // What keeping v in a register over the loop is worth, by the loop's own
    // accesses: those of the loops in it are theirs to save.
    struct Cand { double score; int loop; VReg v; bool written; };
    vector<Cand> cands;
    for (int l = 0; l < (int)all.size(); l++) {
        Loop& loop = all[l];
        vector<int> entries;
        for (int b = 0; b < nb; b++) {
            auto& succs = func.blocks[b].succs;
            if (!loop.inside(b) && find(succs.begin(), succs.end(), loop.head) != succs.end()) entries.push_back(b);
        }
        if (entries.size() != 1 || func.blocks[entries[0]].instrs.empty()) continue;
        int pre = loop.pre = entries[0];
        for (int b = 0; b < nb; b++)
            if (loop.inside(b))
                for (int to : func.blocks[b].succs) if (!loop.inside(to)) loop.exits.insert(to);
        for (int b = 0; b < nb; b++)
            if (!loop.inside(b))
                for (int to : func.blocks[b].succs) if (loop.exits.count(to)) loop.sharedExits.insert(to);
        loop.spans = {{blockStart[pre + 1] - 1, blockStart[pre + 1] - 1}};
        for (int b = 0; b < nb; b++)
            if (loop.inside(b) && blockStart[b] < blockStart[b + 1]) loop.spans.push_back({blockStart[b], blockStart[b + 1] - 1});
        for (int b : loop.exits) loop.spans.push_back({blockStart[b], blockStart[b]});
        for (int b = 0; b < nb; b++)
            if (loop.inside(b) || b == pre)
                for (size_t k = b == pre ? func.blocks[b].instrs.size() - 1 : 0; k < func.blocks[b].instrs.size(); k++)
                    for (PhysReg r : target.clobbers(func.blocks[b].instrs[k])) loop.clobbered.insert(r);

        // What a loop around this one accesses is once each for those this one does.
        map<VReg, int> uses;
        set<pair<int, VReg>> nested;
        set<VReg> written;
        for (int b = 0; b < nb; b++) {
            if (!loop.inside(b)) continue;
            int in = innermost[b];
            while (in != l && all[in].parent != l) in = all[in].parent;
            for (auto& [v, a] : accesses[b]) {
                if (in == l) uses[v] += a.count;
                else if (nested.insert({in, v}).second) uses[v]++;
                if (a.written) written.insert(v);
            }
        }
        for (auto& [v, n] : uses) {
            bool writes = written.count(v);
            if (writes && any_of(loop.sharedExits.begin(), loop.sharedExits.end(), [&, x = v](int b) { return liveInto(b, x); }))
                continue;
            // A value carried to the next iteration is waited for there: its
            // load follows the store.
            bool carried = writes && liveInto(loop.head, v);
            cands.push_back({n * pow(10.0, loop.depth) * (carried ? 2 : 1), l, v, writes});
        }
    }
    stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });

    set<pair<int, VReg>> kept;
    auto keptIn = [&](int l, VReg v) {
        while (l >= 0 && !kept.count({l, v})) l = all[l].parent;
        return l >= 0;
    };
    for (const Cand& c : cands) {
        Loop& loop = all[c.loop];
        VReg v = c.v;
        // A value on the stack may have been computed in a register since, and
        // a loop around this one may keep it in one.
        if (loop.full || !result.at(v).isStack() || keptIn(c.loop, v)) continue;
        auto isFree = [&](PhysReg r) {
            if (loop.clobbered.count(r)) return false;
            for (VReg h : holders[r]) {
                const VRegMeta& m = meta.at(h);
                for (auto [from, to] : loop.spans) {
                    if (m.first_def <= to && m.live_end >= from) return false;
                    // A write nothing reads after it is outside the value's range.
                    if (any_of(m.writes.begin(), m.writes.end(), [&, a = from, z = to](int w) { return a <= w && w <= z; }))
                        return false;
                }
            }
            return true;
        };
        auto reg = find_if(regs.begin(), regs.end(), isFree);
        if (reg == regs.end()) {
            loop.full = true;
            continue;
        }
        kept.insert({c.loop, v});
        VReg copy = next++;
        VRegMeta m;
        m.type = meta.at(v).type;
        m.first_def = loop.spans[0].first;
        m.live_end = loop.spans[0].second;
        for (auto [from, to] : loop.spans) {
            m.first_def = min(m.first_def, from - 1);
            m.live_end = max(m.live_end, to + 1);
        }
        for (int b = 0; b < nb; b++)
            if (loop.inside(b)) {
                for (auto& instr : func.blocks[b].instrs) {
                    renameReads(instr, {{v, copy}});
                    renameWrites(instr, {{v, copy}});
                }
                for (Mov& load : moves.atEnd[b]) if (load.src == v) load.src = copy;
                for (Mov& store : moves.atStart[b]) if (store.dst == v) store.dst = copy;
            }
        if (liveInto(loop.head, v)) moves.atEnd[loop.pre].push_back(Mov{copy, v, m.type});
        if (c.written)
            for (int b : loop.exits) {
                // An inner loop left to there too has stored the latest value.
                auto& stores = moves.atStart[b];
                if (liveInto(b, v) && none_of(stores.begin(), stores.end(), [&](Mov& s) { return s.dst == v; }))
                    stores.push_back(Mov{v, copy, m.type});
            }
        result[copy] = PhysLoc{*reg, m.type};
        holders[*reg].push_back(copy);
        meta[copy] = m;

        // A value only moved into the one kept, right after it is computed, is
        // computed in its register, as the allocation does for a variable's.
        for (int b = 0; b < nb; b++) {
            if (!loop.inside(b)) continue;
            auto& instrs = func.blocks[b].instrs;
            for (int k = 1; k < (int)instrs.size(); k++) {
                auto* mv = get_if<Mov>(&instrs[k]);
                if (!mv || mv->dst != copy) continue;
                auto it = result.find(mv->src);
                if (it == result.end() || !it->second.isStack() || it->second.inPlace()) continue;
                const VRegMeta& m = meta.at(mv->src);
                int at = blockStart[b] + k;
                if (m.writes.size() != 1 || m.accesses.size() != 2 || m.first_def != at - 1 || m.type != meta.at(mv->dst).type)
                    continue;
                VOperands ops = operandsOf(instrs[k - 1]);
                if (find(ops.reads.begin(), ops.reads.end(), mv->dst) != ops.reads.end()) {
                    auto [dst, shared] = sharedOperands(instrs[k - 1]);
                    if (find(shared.begin(), shared.end(), mv->dst) == shared.end()) continue;
                }
                it->second = PhysLoc{result.at(mv->dst).reg, m.type};
                holders[it->second.reg].push_back(mv->src);
            }
        }
    }
}
