/// Inlining.
///
/// @file PlnVInline.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVInline.h"
#include <algorithm>
#include <cassert>
#include <functional>
#include <map>
#include <set>

using namespace std;

int inlineSize(const VFunc& func)
{
    int n = 0;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (!holds_alternative<DeclVar>(instr) && !holds_alternative<BlockEnter>(instr)
                    && !holds_alternative<BlockLeave>(instr))
                n++;
    return n;
}

// Renames every VReg an instruction names, and every label it jumps to.
static void rename(VInstr& instr, const function<VReg(VReg)>& reg, const function<string(const string&)>& label)
{
    visit([&](auto& i) {
        using T = decay_t<decltype(i)>;
        // Register allocation's moves, which name physical registers, come after inlining.
        if constexpr (is_same_v<T, ParamIn>) { assert(false); return; }
        if constexpr (is_same_v<T, Jmp> || is_same_v<T, CondJmp> || is_same_v<T, CmpJmp>) i.label = label(i.label);
        if constexpr (requires { i.dst = 0; }) i.dst = reg(i.dst);
        if constexpr (requires { i.src = 0; }) i.src = reg(i.src);
        if constexpr (requires { i.lhs; i.rhs; }) { i.lhs = reg(i.lhs); i.rhs = reg(i.rhs); }
        if constexpr (requires { i.lo; i.hi; }) { i.lo = reg(i.lo); i.hi = reg(i.hi); }
        if constexpr (requires { i.base; }) i.base = reg(i.base);
        if constexpr (requires { i.idx; }) i.idx = reg(i.idx);
        if constexpr (requires { i.ptr; }) i.ptr = reg(i.ptr);
        if constexpr (requires { i.local; }) i.local = reg(i.local);
        if constexpr (requires { i.cond; }) i.cond = reg(i.cond);
        if constexpr (requires { i.v; }) i.v = reg(i.v);
        if constexpr (requires { i.args; }) for (VReg& a : i.args) a = reg(a);
        if constexpr (requires { i.dsts; }) for (VReg& d : i.dsts) d = reg(d);
        if constexpr (requires { i.rets; }) for (VReg& r : i.rets) r = reg(r);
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

    // Replaces the call ending f.blocks[b] at instrs[k] with a copy of g's body;
    // returns the index of the block holding what followed the call.
    // literal: the label in this module of a literal g's module holds.
    size_t expand(VFunc& f, size_t b, size_t k, const VFunc& g,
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

        for (size_t gi = 0; gi < g.blocks.size(); gi++) {
            const VBlock& gb = g.blocks[gi];
            VBlock nb{gb.label.empty() ? "" : label(gb.label), {}};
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
                rename(copy, reg, label);
                if (auto* fa = get_if<FrameAddr>(&copy)) fa->block += frameBase;
                if (literal) {
                    if (auto* l = get_if<LeaLabel>(&copy)) l->label = literal(l->label);
                    if (auto* l = get_if<InitVarF>(&copy)) l->label = literal(l->label);
                }
                nb.instrs.push_back(move(copy));
            }
            blocks.push_back(move(nb));
        }
        blocks.push_back(move(cont));

        size_t n = blocks.size();
        f.blocks.erase(f.blocks.begin() + b);
        f.blocks.insert(f.blocks.begin() + b, make_move_iterator(blocks.begin()), make_move_iterator(blocks.end()));
        return b + n - 1;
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
        function<void(int)> visit = [&](int v) {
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

// A function of another module, expanded only when its body names nothing
// that module keeps to itself; the literals it names are copied.
class Foreign {
    VProg& prog_;
    const InlineSource& source_;
    int maxSize_;
    struct Module {
        const VProg* prog = nullptr;
        int id = 0;
        map<string, int> byName;
        set<string> hidden;  // functions and static variables it does not export
        vector<bool> recursive;
        map<string, string> literals;  // label there -> label here
    };
    map<string, Module> modules_;
    map<string, bool> eligible_;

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
                const VProg& p = *m.prog;
                vector<set<int>> edges(p.funcs.size());
                for (int i = 0; i < (int)p.funcs.size(); i++) {
                    m.byName[p.funcs[i].name] = i;
                    if (!p.funcs[i].isExport) m.hidden.insert(p.funcs[i].name);
                }
                for (auto& s : p.bss)
                    if (!s.isExport) m.hidden.insert(s.label);
                for (int i = 0; i < (int)p.funcs.size(); i++)
                    for (auto& b : p.funcs[i].blocks)
                        for (auto& instr : b.instrs)
                            if (auto* c = get_if<CallPln>(&instr); c && m.byName.count(c->name))
                                edges[i].insert(m.byName[c->name]);
                m.recursive = CallGraph(move(edges)).recursive;
            }
            it = modules_.emplace(id, move(m)).first;
        }
        return it->second.prog ? &it->second : nullptr;
    }

    bool reachable(const Module& m, const VFunc& g)
    {
        for (auto& b : g.blocks)
            for (auto& instr : b.instrs) {
                if (auto* c = get_if<CallPln>(&instr); c && m.hidden.count(c->name)) return false;
                if (auto* l = get_if<LeaLabel>(&instr); l && m.hidden.count(l->label)) return false;
            }
        return true;
    }

public:
    Foreign(VProg& prog, const InlineSource& source, int maxSize)
        : prog_(prog), source_(source), maxSize_(maxSize) {}

    // The function to expand for a call to `name`, or null.
    const VFunc* callee(const string& name)
    {
        Module* m = module(name);
        if (!m) return nullptr;
        auto it = m->byName.find(name);
        if (it == m->byName.end()) return nullptr;
        const VFunc& g = m->prog->funcs[it->second];
        auto [e, added] = eligible_.try_emplace(name, false);
        if (added)
            e->second = g.isExport && !m->recursive[it->second] && inlineSize(g) <= maxSize_ && reachable(*m, g);
        return e->second ? &g : nullptr;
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
    // alone calls once.
    function<bool(int)> runsOnce = [&](int f) {
        if (prog.funcs[f].name.ends_with("..main")) return true;
        return onlyCallSite(f) && !graph.recursive[f] && runsOnce(callerOf[f]);
    };
    vector<bool> once(n);
    for (int f = 0; f < n; f++) once[f] = runsOnce(f);

    Inliner inliner(prog);
    Foreign foreign(prog, source, maxSize);
    vector<bool> absorbed(n);
    for (auto& scc : graph.sccs)
        for (int i : scc) {
            VFunc& f = prog.funcs[i];
            bool changed = false;
            for (size_t b = 0; b < f.blocks.size(); b++)
                for (size_t k = 0; k < f.blocks[b].instrs.size(); k++) {
                    auto* c = get_if<CallPln>(&f.blocks[b].instrs[k]);
                    if (!c) continue;
                    if (!byName.count(c->name)) {
                        const VFunc* g = once[i] ? nullptr : foreign.callee(c->name);
                        if (!g) continue;
                        string name = c->name;
                        b = inliner.expand(f, b, k, *g, [&](const string& l) { return foreign.literal(name, l); });
                        k = -1;
                        changed = true;
                        continue;
                    }
                    int j = byName[c->name];
                    if (graph.recursive[j]) continue;
                    bool absorb = onlyCallSite(j);
                    if (!absorb && (once[i] || inlineSize(prog.funcs[j]) > maxSize)) continue;
                    b = inliner.expand(f, b, k, prog.funcs[j]);
                    k = -1;
                    changed = true;
                    if (absorb) absorbed[j] = true;
                }
            if (changed) f.linkBlocks();
        }

    vector<VFunc> kept;
    for (int i = 0; i < n; i++)
        if (!absorbed[i]) kept.push_back(move(prog.funcs[i]));
    prog.funcs = move(kept);
}
