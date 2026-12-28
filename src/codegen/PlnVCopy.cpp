/// Transform of copies between variables.
///
/// @file PlnVCopy.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransformInternal.h"
#include <algorithm>
#include <map>
#include <set>

using namespace std;

namespace {

struct Move {
    VReg dst, src;
    bool defines;  // a Copy, which defines dst; a Mov updates it
};

optional<Move> moveOf(const VInstr& instr)
{
    if (auto* c = get_if<Copy>(&instr)) return Move{c->dst, c->src, true};
    if (auto* m = get_if<Mov>(&instr)) return Move{m->dst, m->src, false};
    return nullopt;
}

// Which of the values related are live at the same time as another, holding
// something else than it.
map<VReg, set<VReg>> interference(const VFunc& func, const set<VReg>& related)
{
    size_t n = func.blocks.size();
    vector<set<VReg>> liveIn(n);
    map<VReg, set<VReg>> clash;
    auto clashes = [&](VReg a, VReg b) { clash[a].insert(b); clash[b].insert(a); };
    // Goes over a block backwards from what is live after it.
    auto walk = [&](size_t b, bool record) {
        set<VReg> live;
        for (int s : func.blocks[b].succs) live.insert(liveIn[s].begin(), liveIn[s].end());
        const auto& instrs = func.blocks[b].instrs;
        for (size_t k = instrs.size(); k-- > 0;) {
            VOperands ops = operandsOf(instrs[k]);
            // A declared variable holds nothing yet.
            if (record && !holds_alternative<DeclVar>(instrs[k])) {
                optional<Move> m = moveOf(instrs[k]);
                for (auto& [v, t] : ops.writes) {
                    if (!related.count(v)) continue;
                    for (VReg w : live) if (w != v && !(m && m->src == w)) clashes(v, w);
                    for (auto& [w, wt] : ops.writes) if (w != v) clashes(v, w);
                }
            }
            for (auto& [v, t] : ops.writes) live.erase(v);
            for (VReg v : ops.reads) if (related.count(v)) live.insert(v);
        }
        return live;
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t b = n; b-- > 0;) {
            set<VReg> live = walk(b, false);
            if (live == liveIn[b]) continue;
            liveIn[b] = move(live);
            changed = true;
        }
    }
    for (size_t b = 0; b < n; b++) walk(b, true);
    return clash;
}

} // namespace

void mergeCopies(VFunc& func, const PlnTarget& target)
{
    // A parameter on the caller's stack stays there, and what is merged with it would too.
    set<VReg> params, fixed = addrTakenLocals(func);
    size_t ints = 0;
    for (auto& [v, t] : func.params) {
        params.insert(v);
        if (isIntType(t) && ints++ >= target.intArgs.size()) fixed.insert(v);
    }
    // How many instructions define each value, updates and declarations aside.
    map<VReg, int> defs;
    map<VReg, VRegType> types;
    for (auto& [v, t] : func.params) { defs[v]++; types[v] = t; }
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            if (auto* d = get_if<DeclVar>(&instr)) types[d->dst] = d->type;
            if (holds_alternative<Mov>(instr) || holds_alternative<DeclVar>(instr)) continue;
            for (auto& [v, t] : operandsOf(instr).writes) { defs[v]++; types[v] = t; }
            // A constant is an operand where it is read.
            if (auto* i = get_if<MovImm>(&instr)) fixed.insert(i->dst);
        }

    vector<Move> moves;
    set<VReg> related;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            optional<Move> m = moveOf(instr);
            if (!m || m->dst == m->src || fixed.count(m->dst) || fixed.count(m->src)
                    || !isIntType(types[m->dst]) || types[m->dst] != types[m->src]) continue;
            moves.push_back(*m);
            related.insert({m->dst, m->src});
        }
    if (moves.empty()) return;
    func.linkBlocks();
    map<VReg, set<VReg>> clash = interference(func, related);

    map<VReg, VReg> into;
    auto merged = [&](VReg v) {
        for (auto it = into.find(v); it != into.end(); it = into.find(v)) v = it->second;
        return v;
    };
    for (auto& m : moves) {
        VReg a = merged(m.dst), b = merged(m.src);
        if (a == b || clash[a].count(b)) continue;
        // The copies between them go. Only updates may come beside one
        // definition, as in any variable.
        int gone = 0;
        for (auto& o : moves) {
            VReg d = merged(o.dst), s = merged(o.src);
            gone += o.defines && ((d == a && s == b) || (d == b && s == a));
        }
        if (defs[a] + defs[b] - gone > 1) continue;
        if (params.count(a)) swap(a, b);
        into[a] = b;
        defs[b] += defs[a] - gone;
        for (VReg w : clash[a]) { clash[b].insert(w); clash[w].insert(b); }
    }
    if (into.empty()) return;

    set<VReg> joined;
    for (auto& [v, to] : into) joined.insert({v, merged(v)});
    for (auto& b : func.blocks) {
        erase_if(b.instrs, [&](VInstr& instr) {
            if (auto* d = get_if<DeclVar>(&instr)) return joined.count(d->dst) > 0;
            if (auto* l = get_if<BlockLeave>(&instr)) {
                erase_if(l->expiredVars, [&](VReg v) { return joined.count(v) > 0; });
                return false;
            }
            renameInstr(instr, merged, [](const string& l) { return l; });
            optional<Move> m = moveOf(instr);
            return m && m->dst == m->src;
        });
    }
}
