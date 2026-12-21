/// Register allocation: stack values a loop only reads, kept in registers left free.
///
/// @file PlnRegReload.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnRegAllocInternal.h"
#include <algorithm>
#include <set>

using namespace std;

void reloadBeforeLoops(VFunc& func, const PlnTarget& target, const vector<PhysReg>& regs,
                       const map<int, vector<char>>& loops, map<VReg, VRegMeta>& meta, RegMap& result,
                       map<int, vector<VInstr>>& atBlockEnd)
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

        map<VReg, int> reads;
        set<VReg> written;
        for (int b = 0; b < nb; b++)
            if (inside(b)) {
                for (auto& instr : func.blocks[b].instrs) {
                    VOperands ops = operandsOf(instr);
                    for (VReg v : ops.reads) reads[v]++;
                    for (auto& [v, t] : ops.writes) written.insert(v);
                }
                if (auto it = atBlockEnd.find(b); it != atBlockEnd.end())
                    for (auto& load : it->second) reads[get<Mov>(load).src]++;
            }
        vector<VReg> values;
        for (auto& [v, n] : reads) {
            auto it = result.find(v);
            if (it == result.end() || !it->second.isStack() || it->second.inPlace() || written.count(v)
                    || meta.at(v).addrTaken || inXmm(meta.at(v).type) || isX87(meta.at(v).type))
                continue;
            values.push_back(v);
        }
        if (values.empty()) continue;
        stable_sort(values.begin(), values.end(), [&](VReg a, VReg b) { return reads[a] > reads[b]; });

        // The instructions the register is to hold the value over: the loop's,
        // and the one ending the block before it.
        vector<pair<int, int>> spans = {{blockStart[pre + 1] - 1, blockStart[pre + 1] - 1}};
        for (int b = 0; b < nb; b++)
            if (inside(b) && blockStart[b] < blockStart[b + 1]) spans.push_back({blockStart[b], blockStart[b + 1] - 1});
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
            atBlockEnd[pre].push_back(Mov{copy, v, m.type});
            result[copy] = PhysLoc{*reg, m.type};
            holders[*reg].push_back(copy);
            meta[copy] = m;
            kept[v] = copy;
        }
        if (kept.empty()) continue;
        for (int b = 0; b < nb; b++)
            if (inside(b)) {
                for (auto& instr : func.blocks[b].instrs) renameReads(instr, kept);
                if (auto it = atBlockEnd.find(b); it != atBlockEnd.end())
                    for (auto& load : it->second) renameReads(load, kept);
            }
    }
}
