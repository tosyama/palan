/// Register allocation: stack values a loop uses, kept in registers left free.
///
/// @file PlnRegReload.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnRegAllocInternal.h"
#include <algorithm>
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

    // Inner loops first: a register left free is worth more there. A loop around
    // them takes what they left, the loads before them included.
    vector<pair<int, int>> order;  // (blocks in the loop, header)
    for (auto& [head, body] : loops) order.push_back({count(body.begin(), body.end(), 1), head});
    sort(order.begin(), order.end());

    for (auto [size, head] : order) {
        const vector<char>& body = loops.at(head);
        auto inside = [&](int b) { return body[b] != 0; };
        vector<int> entries;
        for (int b = 0; b < nb; b++) {
            auto& succs = func.blocks[b].succs;
            if (!inside(b) && find(succs.begin(), succs.end(), head) != succs.end()) entries.push_back(b);
        }
        if (entries.size() != 1 || func.blocks[entries[0]].instrs.empty()) continue;
        int pre = entries[0];
        set<int> exits;
        for (int b = 0; b < nb; b++)
            if (inside(b))
                for (int to : func.blocks[b].succs) if (!inside(to)) exits.insert(to);
        set<int> sharedExits;  // reached from outside the loop too
        for (int b = 0; b < nb; b++)
            if (!inside(b))
                for (int to : func.blocks[b].succs) if (exits.count(to)) sharedExits.insert(to);

        map<VReg, int> uses;
        set<VReg> written;
        for (int b = 0; b < nb; b++)
            if (inside(b)) {
                for (auto& instr : func.blocks[b].instrs) {
                    VOperands ops = operandsOf(instr);
                    for (VReg v : ops.reads) uses[v]++;
                    for (auto& [v, t] : ops.writes) { uses[v]++; written.insert(v); }
                }
                for (Mov& load : moves.atEnd[b]) uses[load.src]++;
                for (Mov& store : moves.atStart[b]) { uses[store.dst]++; written.insert(store.dst); }
            }
        vector<VReg> values;
        for (auto& [v, n] : uses) {
            auto it = result.find(v);
            if (it == result.end() || !it->second.isStack() || it->second.inPlace()
                    || meta.at(v).addrTaken || inXmm(meta.at(v).type) || isX87(meta.at(v).type))
                continue;
            if (written.count(v) && any_of(sharedExits.begin(), sharedExits.end(), [&, x = v](int b) { return liveInto(b, x); }))
                continue;
            values.push_back(v);
        }
        if (values.empty()) continue;
        stable_sort(values.begin(), values.end(), [&](VReg a, VReg b) { return uses[a] > uses[b]; });

        // The instructions the register is to hold the value over: the loop's,
        // the one ending the block before it, and the first after it.
        vector<pair<int, int>> spans = {{blockStart[pre + 1] - 1, blockStart[pre + 1] - 1}};
        for (int b = 0; b < nb; b++)
            if (inside(b) && blockStart[b] < blockStart[b + 1]) spans.push_back({blockStart[b], blockStart[b + 1] - 1});
        for (int b : exits) spans.push_back({blockStart[b], blockStart[b]});
        set<PhysReg> clobbered;
        for (int b = 0; b < nb; b++)
            if (inside(b) || b == pre)
                for (size_t k = b == pre ? func.blocks[b].instrs.size() - 1 : 0; k < func.blocks[b].instrs.size(); k++)
                    for (PhysReg r : target.clobbers(func.blocks[b].instrs[k])) clobbered.insert(r);
        auto isFree = [&](PhysReg r) {
            if (clobbered.count(r)) return false;
            for (VReg v : holders[r]) {
                const VRegMeta& m = meta.at(v);
                for (auto [from, to] : spans) {
                    if (m.first_def <= to && m.live_end >= from) return false;
                    // A write nothing reads after it is outside the value's range.
                    if (any_of(m.writes.begin(), m.writes.end(), [&, a = from, z = to](int w) { return a <= w && w <= z; }))
                        return false;
                }
            }
            return true;
        };

        map<VReg, VReg> kept;
        auto reg = regs.begin();
        for (VReg v : values) {
            while (reg != regs.end() && !isFree(*reg)) ++reg;
            if (reg == regs.end()) break;
            VReg copy = next++;
            VRegMeta m;
            m.type = meta.at(v).type;
            m.first_def = spans[0].first;
            m.live_end = spans[0].second;
            for (auto [from, to] : spans) {
                m.first_def = min(m.first_def, from - 1);
                m.live_end = max(m.live_end, to + 1);
            }
            if (liveInto(head, v)) moves.atEnd[pre].push_back(Mov{copy, v, m.type});
            if (written.count(v))
                for (int b : exits) {
                    // An inner loop left to there too has stored the latest value.
                    auto& stores = moves.atStart[b];
                    if (liveInto(b, v) && none_of(stores.begin(), stores.end(), [&, x = v](Mov& s) { return s.dst == x; }))
                        stores.push_back(Mov{v, copy, m.type});
                }
            result[copy] = PhysLoc{*reg, m.type};
            holders[*reg].push_back(copy);
            meta[copy] = m;
            kept[v] = copy;
        }
        if (kept.empty()) continue;
        for (int b = 0; b < nb; b++)
            if (inside(b)) {
                for (auto& instr : func.blocks[b].instrs) {
                    renameReads(instr, kept);
                    renameWrites(instr, kept);
                }
                for (Mov& load : moves.atEnd[b])
                    if (auto it = kept.find(load.src); it != kept.end()) load.src = it->second;
                for (Mov& store : moves.atStart[b])
                    if (auto it = kept.find(store.dst); it != kept.end()) store.dst = it->second;
            }

        // A value only moved into one kept, right after it is computed, is
        // computed in its register, as the allocation does for a variable's.
        set<VReg> copies;
        for (auto& [v, copy] : kept) copies.insert(copy);
        for (int b = 0; b < nb; b++) {
            if (!inside(b)) continue;
            auto& instrs = func.blocks[b].instrs;
            for (int k = 1; k < (int)instrs.size(); k++) {
                auto* mv = get_if<Mov>(&instrs[k]);
                if (!mv || !copies.count(mv->dst)) continue;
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
