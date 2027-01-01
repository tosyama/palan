/// Inlining.
///
/// @file PlnVInline.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVInline.h"
#include "PlnVTransform.h"
#include <algorithm>
#include <cassert>
#include <functional>
#include <map>
#include <set>

using namespace std;

int inlineSize(const VFunc& func)
{
    // A struct returned through a frame block goes once the function is
    // transformed, and a copy mostly goes where register allocation gives
    // both values one register.
    VFunc g = func;
    foldAddrOffsets(g);
    forwardFrameStores(g);
    removeDeadDefs(g);
    int n = 0;
    for (auto& b : g.blocks)
        for (auto& instr : b.instrs)
            if (!holds_alternative<DeclVar>(instr) && !holds_alternative<BlockEnter>(instr)
                    && !holds_alternative<BlockLeave>(instr) && !holds_alternative<Copy>(instr))
                n++;
    return n;
}

void renameInstr(VInstr& instr, const function<VReg(VReg)>& reg, const function<string(const string&)>& label)
{
    visit([&](auto& i) {
        using T = decay_t<decltype(i)>;
        // Register allocation's moves and home slots come after the transforms.
        if constexpr (is_same_v<T, ParamIn> || is_same_v<T, SaveHome> || is_same_v<T, LoadHome>) {
            assert(false); return; // LCOV_EXCL_LINE
        }
        if constexpr (is_same_v<T, Jmp> || is_same_v<T, CondJmp> || is_same_v<T, CmpJmp>
                      || is_same_v<T, MaskJmp>) i.label = label(i.label);
        if constexpr (requires { i.dst = 0; }) i.dst = reg(i.dst);
        if constexpr (requires { i.src = 0; }) i.src = reg(i.src);
        if constexpr (requires { i.lhs; i.rhs; }) { i.lhs = reg(i.lhs); i.rhs = reg(i.rhs); }
        if constexpr (requires { i.lo; i.hi; }) { i.lo = reg(i.lo); i.hi = reg(i.hi); }
        if constexpr (requires { i.len; }) i.len = reg(i.len);
        if constexpr (requires { i.mask; }) i.mask = reg(i.mask);
        if constexpr (requires { i.base; }) i.base = reg(i.base);
        if constexpr (requires { i.idx; }) i.idx = reg(i.idx);
        if constexpr (requires { i.ptr; }) i.ptr = reg(i.ptr);
        if constexpr (requires { i.local; }) i.local = reg(i.local);
        if constexpr (requires { i.cond; }) i.cond = reg(i.cond);
        if constexpr (requires { i.args; }) for (VReg& a : i.args) a = reg(a);
        if constexpr (requires { i.rets; }) for (VReg& v : i.rets) v = reg(v);
        if constexpr (requires { i.dsts; }) for (VReg& d : i.dsts) d = reg(d);
        if constexpr (requires { i.expiredVars; }) for (VReg& v : i.expiredVars) v = reg(v);
        if constexpr (requires { i.callee; }) { if (i.callee) i.callee = reg(*i.callee); }
    }, instr);
}

static VReg nextVReg(const VProg& prog)
{
    VReg next = 0;
    for (auto& f : prog.funcs) {
        for (auto& [v, t] : f.params) next = max(next, v + 1);
        for (auto& b : f.blocks)
            for (auto& instr : b.instrs) {
                VOperands ops = operandsOf(instr);
                for (auto& [v, t] : ops.writes) next = max(next, v + 1);
                for (VReg v : ops.reads) next = max(next, v + 1);
            }
    }
    return next;
}

namespace {

class Inliner {
    VProg& prog_;
    VReg next_;
    int copies_ = 0;

public:
    Inliner(VProg& prog) : prog_(prog), next_(nextVReg(prog)) {}

    // Replaces the call at f.blocks[b].instrs[k] with a copy of g's body;
    // returns the block and the index in it of what followed the call.
    // literal: the label in this module of a literal g's module holds.
    pair<size_t, size_t> expand(VFunc& f, size_t b, size_t k, const VFunc& g,
                  const function<string(const string&)>& literal = {})
    {
        CallPln call = get<CallPln>(f.blocks[b].instrs[k]);
        assert(call.args.size() == g.params.size());

        map<VReg, VReg> regs;
        auto reg = [&](VReg v) {
            auto [it, added] = regs.try_emplace(v, next_);
            if (added) next_++;
            return it->second;
        };
        string tag = ".Linl" + to_string(copies_++);
        auto label = [&](const string& l) { return tag + "_" + l.substr(l.rfind('.') + 1); };
        string endLabel = tag + "_end";

        int returns = 0;
        for (auto& gb : g.blocks)
            for (auto& instr : gb.instrs)
                if (holds_alternative<RetPln>(instr)) returns++;
        size_t nDsts = call.dsts.size();

        vector<VBlock> blocks;
        VBlock& at = f.blocks[b];
        VBlock pre{at.label, vector<VInstr>(make_move_iterator(at.instrs.begin()),
                                            make_move_iterator(at.instrs.begin() + k))};
        VBlock cont{endLabel, vector<VInstr>(make_move_iterator(at.instrs.begin() + k + 1),
                                             make_move_iterator(at.instrs.end()))};
        // A parameter is a variable of the callee, which may assign it.
        for (size_t p = 0; p < g.params.size(); p++)
            pre.instrs.push_back(Copy{reg(g.params[p].first), call.args[p], g.params[p].second});
        // A value returned on several paths is a variable each path assigns.
        if (returns > 1)
            for (size_t d = 0; d < nDsts; d++)
                pre.instrs.push_back(DeclVar{call.dsts[d], call.retTypes[d]});
        blocks.push_back(move(pre));

        int frameBase = f.frameBlocks.size();
        f.frameBlocks.insert(f.frameBlocks.end(), g.frameBlocks.begin(), g.frameBlocks.end());

        // A block starts only at a label or after a jump or a return: g's
        // entry goes on from the call, and what followed the call goes on from
        // a return that ends g's last block.
        bool joinCont = returns == 1 && !g.blocks.back().instrs.empty()
                     && holds_alternative<RetPln>(g.blocks.back().instrs.back());
        for (size_t gi = 0; gi < g.blocks.size(); gi++) {
            const VBlock& gb = g.blocks[gi];
            if (gi > 0) blocks.push_back({gb.label.empty() ? "" : label(gb.label), {}});
            VBlock& nb = blocks.back();
            for (auto& instr : gb.instrs) {
                if (auto* r = get_if<RetPln>(&instr)) {
                    assert(r->rets.size() >= nDsts);
                    for (size_t d = 0; d < nDsts; d++) {
                        if (returns > 1) nb.instrs.push_back(Mov{call.dsts[d], reg(r->rets[d]), call.retTypes[d]});
                        else nb.instrs.push_back(Copy{call.dsts[d], reg(r->rets[d]), call.retTypes[d]});
                    }
                    if (gi + 1 < g.blocks.size()) nb.instrs.push_back(Jmp{endLabel});
                    continue;
                }
                VInstr copy = instr;
                renameInstr(copy, reg, label);
                if (auto* fa = get_if<FrameAddr>(&copy)) fa->block += frameBase;
                if (literal) {
                    if (auto* l = get_if<LeaLabel>(&copy)) l->label = literal(l->label);
                    if (auto* l = get_if<InitVarF>(&copy)) l->label = literal(l->label);
                }
                nb.instrs.push_back(move(copy));
            }
        }
        size_t at_k = 0;
        if (joinCont) {
            at_k = blocks.back().instrs.size();
            blocks.back().instrs.insert(blocks.back().instrs.end(), make_move_iterator(cont.instrs.begin()),
                                        make_move_iterator(cont.instrs.end()));
        } else {
            blocks.push_back(move(cont));
        }

        size_t n = blocks.size();
        f.blocks.erase(f.blocks.begin() + b);
        f.blocks.insert(f.blocks.begin() + b, make_move_iterator(blocks.begin()), make_move_iterator(blocks.end()));
        return {b + n - 1, at_k};
    }
};

// Strongly connected components of the call graph, each after those it calls.
struct CallGraph {
    vector<set<int>> callees;
    vector<vector<int>> sccs;
    vector<bool> recursive;

    explicit CallGraph(vector<set<int>> edges) : callees(move(edges)), recursive(callees.size())
    {
        int n = callees.size(), counter = 0;
        vector<int> index(n, -1), low(n, 0);
        vector<bool> onStack(n);
        vector<int> stack;
        function<void(int)> visit = [&](int v) { // LCOV_EXCL_LINE -- only exception cleanup is attributed here
            index[v] = low[v] = counter++;
            stack.push_back(v);
            onStack[v] = true;
            for (int w : callees[v]) {
                if (index[w] < 0) { visit(w); low[v] = min(low[v], low[w]); }
                else if (onStack[w]) low[v] = min(low[v], index[w]);
            }
            if (low[v] != index[v]) return;
            vector<int> scc;
            int w;
            do {
                w = stack.back();
                stack.pop_back();
                onStack[w] = false;
                scc.push_back(w);
            } while (w != v);
            for (int u : scc) recursive[u] = scc.size() > 1 || callees[u].count(u);
            sccs.push_back(move(scc));
        };
        for (int v = 0; v < n; v++)
            if (index[v] < 0) visit(v);
    }
};

// Another module's functions, and the literals the copies of them name.
class Foreign {
    VProg& prog_;
    const InlineSource& source_;
    int maxSize_;
    struct Module {
        const VProg* prog = nullptr;
        int id = 0;
        map<string, int> byName;
        set<string> candidates;
        map<string, string> literals;  // label there -> label here
    };
    map<string, Module> modules_;

    Module* module(const string& name)
    {
        size_t at = name.find("..");
        if (!source_ || at == string::npos) return nullptr;
        string id = name.substr(0, at);
        auto it = modules_.find(id);
        if (it == modules_.end()) {
            Module m;
            m.prog = source_(id);
            m.id = modules_.size();
            if (m.prog) {
                for (int i = 0; i < (int)m.prog->funcs.size(); i++) m.byName[m.prog->funcs[i].name] = i;
                m.candidates = inlineCandidates(*m.prog, maxSize_);
            }
            it = modules_.emplace(id, move(m)).first;
        }
        return it->second.prog ? &it->second : nullptr;
    }

public:
    Foreign(VProg& prog, const InlineSource& source, int maxSize)
        : prog_(prog), source_(source), maxSize_(maxSize) {}

    // The function to expand for a call to `name`, or null.
    const VFunc* callee(const string& name)
    {
        Module* m = module(name);
        if (!m || !m->candidates.count(name)) return nullptr;
        return &m->prog->funcs[m->byName[name]];
    }

    // The label here of what `label` names in the module of the function `name`.
    string literal(const string& name, const string& label)
    {
        Module& m = *module(name);
        if (auto it = m.literals.find(label); it != m.literals.end()) return it->second;
        string here = ".Lm" + to_string(m.id) + "_" + label.substr(label.rfind('.') + 1);
        bool copied = false;
        for (auto& d : m.prog->data)
            if (d.label == label) { prog_.data.push_back({here, d.value}); copied = true; }
        for (auto& d : m.prog->floatData)
            if (d.label == label) { prog_.floatData.push_back({here, d.value, d.type}); copied = true; }
        if (!copied) here = label;
        m.literals[label] = here;
        return here;
    }
};

} // namespace

set<string> inlineCandidates(const VProg& prog, int maxSize)
{
    map<string, int> byName;
    set<string> hidden;  // what another module cannot name
    for (int i = 0; i < (int)prog.funcs.size(); i++) {
        byName[prog.funcs[i].name] = i;
        if (!prog.funcs[i].isExport) hidden.insert(prog.funcs[i].name);
    }
    for (auto& s : prog.bss)
        if (!s.isExport) hidden.insert(s.label);
    vector<set<int>> edges(prog.funcs.size());
    for (int i = 0; i < (int)prog.funcs.size(); i++)
        for (auto& b : prog.funcs[i].blocks)
            for (auto& instr : b.instrs)
                if (auto* c = get_if<CallPln>(&instr); c && byName.count(c->name))
                    edges[i].insert(byName[c->name]);
    vector<bool> recursive = CallGraph(move(edges)).recursive;

    set<string> candidates;
    for (int i = 0; i < (int)prog.funcs.size(); i++) {
        const VFunc& g = prog.funcs[i];
        // A top level is called only by the program's entry.
        if (!g.isExport || g.name.ends_with("..main") || recursive[i] || inlineSize(g) > maxSize) continue;
        bool reachable = true;
        for (auto& b : g.blocks)
            for (auto& instr : b.instrs) {
                if (auto* c = get_if<CallPln>(&instr); c && hidden.count(c->name)) reachable = false;
                if (auto* l = get_if<LeaLabel>(&instr); l && hidden.count(l->label)) reachable = false;
            }
        if (reachable) candidates.insert(g.name);
    }
    return candidates;
}

// Whether each block is in a loop: between a block a later one jumps back to
// and that one.
static vector<bool> inLoops(const VFunc& f)
{
    vector<bool> in(f.blocks.size());
    for (size_t b = 0; b < f.blocks.size(); b++)
        for (int s : f.blocks[b].succs)
            for (size_t k = s; k <= b; k++) in[k] = true;
    return in;
} // LCOV_EXCL_LINE

void inlineCalls(VProg& prog, const InlineSource& source, int maxSize)
{
    int n = prog.funcs.size();
    map<string, int> byName;
    for (int i = 0; i < n; i++) byName[prog.funcs[i].name] = i;

    vector<set<int>> edges(n);
    vector<int> sites(n), callerOf(n, -1);
    vector<bool> addrTaken(n);
    for (int i = 0; i < n; i++)
        for (auto& b : prog.funcs[i].blocks)
            for (auto& instr : b.instrs) {
                if (auto* c = get_if<CallPln>(&instr); c && byName.count(c->name)) {
                    int j = byName[c->name];
                    edges[i].insert(j);
                    sites[j]++;
                    callerOf[j] = i;
                }
                if (auto* l = get_if<LeaLabel>(&instr); l && byName.count(l->label))
                    addrTaken[byName[l->label]] = true;
            }
    CallGraph graph(move(edges));

    // Called once, from where it is expanded: the function itself is not needed.
    auto onlyCallSite = [&](int j) {
        return !prog.funcs[j].isExport && !addrTaken[j] && sites[j] == 1;
    };

    // A module's top level runs once and holds its tests, as does what it
    // alone calls once: there a small function is expanded only in a loop.
    function<bool(int)> runsOnce = [&](int f) {
        if (prog.funcs[f].name.ends_with("..main")) return true;
        return onlyCallSite(f) && !graph.recursive[f] && runsOnce(callerOf[f]);
    };
    vector<bool> once(n);
    for (int f = 0; f < n; f++) once[f] = runsOnce(f);

    vector<int> size(n, -1);
    auto sizeOf = [&](int j) { return size[j] < 0 ? (size[j] = inlineSize(prog.funcs[j])) : size[j]; };

    Inliner inliner(prog);
    Foreign foreign(prog, source, maxSize);
    vector<bool> absorbed(n);
    for (auto& scc : graph.sccs)
        for (int i : scc) {
            VFunc& f = prog.funcs[i];
            bool changed = false;
            vector<bool> looped;
            bool stale = true;  // looped, since the last expansion
            auto expandsSmall = [&](size_t b) {
                if (!once[i]) return true;
                if (stale) {
                    f.linkBlocks();
                    looped = inLoops(f);
                    stale = false;
                }
                return (bool)looped[b];
            };
            for (size_t b = 0; b < f.blocks.size(); b++)
                for (size_t k = 0; k < f.blocks[b].instrs.size(); k++) {
                    auto* c = get_if<CallPln>(&f.blocks[b].instrs[k]);
                    if (!c) continue;
                    if (!byName.count(c->name)) {
                        const VFunc* g = expandsSmall(b) ? foreign.callee(c->name) : nullptr;
                        if (!g) continue;
                        string name = c->name;
                        tie(b, k) = inliner.expand(f, b, k, *g, [&](const string& l) { return foreign.literal(name, l); });
                        k--;
                        changed = stale = true;
                        continue;
                    }
                    int j = byName[c->name];
                    if (graph.recursive[j]) continue;
                    bool absorb = onlyCallSite(j);
                    // One call here makes the code grow by at most the function,
                    // and by nothing where the linker then drops it.
                    if (!absorb && ((sites[j] > 1 && sizeOf(j) > maxSize) || !expandsSmall(b))) continue;
                    tie(b, k) = inliner.expand(f, b, k, prog.funcs[j]);
                    k--;
                    changed = stale = true;
                    if (absorb) absorbed[j] = true;
                }
            if (changed) f.linkBlocks();
        }

    vector<VFunc> kept;
    for (int i = 0; i < n; i++)
        if (!absorbed[i]) kept.push_back(move(prog.funcs[i]));
    prog.funcs = move(kept);
}
