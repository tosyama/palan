/// Expansion of loops that run a small constant number of times.
///
/// @file PlnVUnroll.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransformInternal.h"
#include <algorithm>
#include <map>
#include <set>

using namespace std;

namespace {

using Values = map<VReg, long long>;

// The integers known after the instruction, from those known before it; none
// of the locals taken, which change through their addresses too.
void evaluate(const VInstr& instr, const set<VReg>& taken, Values& known)
{
    optional<unsigned long long> v;
    auto value = [&](VReg r) -> optional<unsigned long long> {
        auto it = known.find(r);
        if (it == known.end()) return nullopt;
        return (unsigned long long)it->second;
    };
    if (auto* m = get_if<MovImm>(&instr)) v = m->value;
    else if (auto* i = get_if<InitVar>(&instr)) v = i->imm;
    else if (auto* c = get_if<Copy>(&instr)) v = value(c->src);
    else if (auto* m = get_if<Mov>(&instr)) v = value(m->src);
    else if (auto* c = get_if<Convert>(&instr)) v = value(c->src);
    else if (auto* a = get_if<Add>(&instr)) { if (auto l = value(a->lhs), r = value(a->rhs); l && r) v = *l + *r; }
    else if (auto* s = get_if<Sub>(&instr)) { if (auto l = value(s->lhs), r = value(s->rhs); l && r) v = *l - *r; }
    else if (auto* c = get_if<Cmp>(&instr)) {
        if (auto l = value(c->lhs), r = value(c->rhs); l && r) v = compared(c->op, *l, *r, isSignedInt(c->type));
    }
    for (auto& [w, t] : operandsOf(instr).writes) {
        known.erase(w);
        if (v && isIntType(t) && !taken.count(w)) known[w] = wrapTo(*v, t);
    }
}

// The blocks first to last, last jumping back to first; the one before first
// alone enters it, at first or at last. The variable the test is on is updated
// once, in the block step, which every iteration passes.
struct CountedLoop {
    size_t first, last, step;
    bool atTest;
    VReg var;
    vector<size_t> before;     // the blocks passed on the only way to the loop
    vector<long long> values;  // the variable's at each iteration's start, and after the last
};

optional<CountedLoop> loopAt(const VFunc& func, size_t last, const vector<vector<int>>& preds, const set<VReg>& taken,
                             int maxTimes)
{
    const auto& blocks = func.blocks;
    auto* back = blocks[last].instrs.empty() ? nullptr : get_if<CondJmp>(&blocks[last].instrs.back());
    if (!back) return nullopt;
    size_t first = blocks[last].succs[0];
    if (first > last || first == 0) return nullopt;

    CountedLoop loop{first, last, 0, false, -1, {}, {}};
    int entries = 0;
    for (size_t b = first; b <= last; b++)
        for (int p : preds[b]) {
            if ((size_t)p >= first && (size_t)p <= last) {
                if ((size_t)p >= b && !((size_t)p == last && b == first)) return nullopt;
                continue;
            }
            if ((size_t)p != first - 1 || (b != first && b != last) || ++entries > 1) return nullopt;
            loop.atTest = b != first;
        }
    if (!entries) return nullopt;

    map<VReg, int> writes;
    for (size_t b = first; b <= last; b++)
        for (auto& instr : blocks[b].instrs) {
            if (holds_alternative<CallC>(instr) || holds_alternative<CallPln>(instr) || holds_alternative<CallSys>(instr)
                    || holds_alternative<LeaLocal>(instr)) return nullopt;
            for (auto& [v, t] : operandsOf(instr).writes) writes[v]++;
        }
    // The variable is compared as it is, or widened first.
    VReg tested = back->cond;
    for (auto instr = blocks[last].instrs.rbegin(); instr != blocks[last].instrs.rend(); ++instr) {
        if (auto* c = get_if<Cmp>(&*instr); c && c->dst == tested) loop.var = tested = c->lhs;
        else if (auto* c = get_if<Convert>(&*instr); c && c->dst == tested) loop.var = tested = c->src;
    }
    if (loop.var < 0 || writes[loop.var] != 1) return nullopt;
    bool stepped = false;
    for (size_t b = first; b <= last; b++)
        for (auto& instr : blocks[b].instrs)
            if (auto* m = get_if<Mov>(&instr); m && m->dst == loop.var) { loop.step = b; stepped = true; }
    if (!stepped) return nullopt;
    for (size_t b = first; b < loop.step; b++)
        for (int s : blocks[b].succs)
            if ((size_t)s > loop.step && (size_t)s <= last) return nullopt;

    for (size_t b = first - 1; ; b = preds[b][0]) {
        loop.before.push_back(b);
        if (preds[b].size() != 1 || (size_t)preds[b][0] >= b) break;
    }
    reverse(loop.before.begin(), loop.before.end());
    Values known;
    for (size_t b : loop.before)
        for (auto& instr : blocks[b].instrs) evaluate(instr, taken, known);
    if (!known.count(loop.var)) return nullopt;
    for (auto& [v, n] : writes)
        if (v != loop.var) known.erase(v);

    auto run = [&](size_t b) { for (auto& instr : blocks[b].instrs) evaluate(instr, taken, known); };
    for (bool stepNext = !loop.atTest; ; stepNext = true) {
        if (stepNext) {
            if ((int)loop.values.size() == maxTimes) return nullopt;
            loop.values.push_back(known[loop.var]);
            run(loop.step);
            if (!known.count(loop.var)) return nullopt;
        }
        if (!stepNext || loop.step != last) run(last);
        auto c = known.find(back->cond);
        if (c == known.end()) return nullopt;
        if ((c->second == 0) != back->jumpIfZero) break;
    }
    if (loop.values.empty()) return nullopt;
    loop.values.push_back(known[loop.var]);
    return loop;
}

// Replaces the loop with a copy of its body for each time it runs, in which
// the variable is a constant.
void unroll(VFunc& func, const CountedLoop& loop, const set<VReg>& inside, const set<VReg>& taken)
{
    auto& blocks = func.blocks;
    // What was computed from the variable before the loop is a constant too, and
    // the variable then goes.
    Values known;
    map<VReg, int> defs = defCounts(func);
    for (size_t b : loop.before)
        for (auto& instr : blocks[b].instrs) {
            evaluate(instr, taken, known);
            VOperands ops = operandsOf(instr);
            if (ops.writes.size() != 1 || holds_alternative<InitVar>(instr)) continue;
            auto [v, t] = ops.writes[0];
            if (defs[v] == 1 && known.count(v) && t != VRegType::Ptr64
                    && count(ops.reads.begin(), ops.reads.end(), loop.var))
                instr = MovImm{v, t, known[v]};
        }

    VRegType type = VRegType::Int64;
    set<string> labels;
    for (size_t b = loop.first; b <= loop.last; b++) {
        labels.insert(blocks[b].label);
        for (auto& instr : blocks[b].instrs)
            if (auto* m = get_if<Mov>(&instr); m && m->dst == loop.var) type = m->type;
    }
    VReg next = nextVReg(func);
    vector<VBlock> copies;
    for (size_t k = 0; k + 1 < loop.values.size(); k++) {
        const string suffix = "_u" + to_string(k);
        map<VReg, VReg> to;
        for (VReg v : inside) to[v] = next++;
        VReg old = next++, stepped = next++;
        to[loop.var] = old;
        auto reg = [&](VReg v) { auto it = to.find(v); return it == to.end() ? v : it->second; };
        auto label = [&](const string& l) { return labels.count(l) ? l + suffix : l; };
        copies.push_back({"", {MovImm{old, type, loop.values[k]}, MovImm{stepped, type, loop.values[k + 1]}}, {}});
        for (size_t b = loop.first; b <= loop.last; b++) {
            VBlock blk{blocks[b].label.empty() ? "" : label(blocks[b].label), {}, {}};
            for (VInstr instr : blocks[b].instrs) {
                if (auto* m = get_if<Mov>(&instr); m && m->dst == loop.var) {
                    to[loop.var] = stepped;
                    continue;
                }
                if (b == loop.last && holds_alternative<CondJmp>(instr)) continue;
                renameInstr(instr, reg, label);
                blk.instrs.push_back(move(instr));
            }
            copies.push_back(move(blk));
        }
    }
    if (loop.atTest) blocks[loop.first - 1].instrs.pop_back();
    blocks.erase(blocks.begin() + loop.first, blocks.begin() + loop.last + 1);
    blocks.insert(blocks.begin() + loop.first, make_move_iterator(copies.begin()), make_move_iterator(copies.end()));

    for (auto& b : blocks)
        b.instrs.erase(remove_if(b.instrs.begin(), b.instrs.end(), [&](VInstr& instr) {
            if (auto* l = get_if<BlockLeave>(&instr)) erase(l->expiredVars, loop.var);
            VOperands ops = operandsOf(instr);
            return ops.writes.size() == 1 && ops.writes[0].first == loop.var;
        }), b.instrs.end());
} // LCOV_EXCL_BR_LINE

// A block entered only by falling into it is part of the one before.
void joinBlocks(VFunc& func)
{
    set<string> targets;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            visit([&](auto& i) {
                using T = decay_t<decltype(i)>;
                if constexpr (is_same_v<T, Jmp> || is_same_v<T, CondJmp> || is_same_v<T, CmpJmp>
                              || is_same_v<T, MaskJmp>) targets.insert(i.label);
            }, instr);
    vector<VBlock> joined;
    for (auto& b : func.blocks) {
        bool falls = !joined.empty() && (joined.back().instrs.empty() || !endsBlock(joined.back().instrs.back()));
        if (falls && !targets.count(b.label))
            joined.back().instrs.insert(joined.back().instrs.end(), make_move_iterator(b.instrs.begin()),
                                        make_move_iterator(b.instrs.end()));
        else joined.push_back(move(b));
    }
    func.blocks = move(joined);
    func.linkBlocks();
}

} // namespace

bool unrollLoops(VFunc& func)
{
    const int maxTimes = 8;
    const size_t maxSize = 128;
    const set<VReg> taken = addrTakenLocals(func);
    bool any = false;
    func.linkBlocks();
    for (size_t at = 0; at < func.blocks.size(); at++) {
        // Most blocks jump back nowhere.
        if (none_of(func.blocks[at].succs.begin(), func.blocks[at].succs.end(), [&](int s) { return (size_t)s <= at; }))
            continue;
        vector<vector<int>> preds(func.blocks.size());
        for (size_t b = 0; b < func.blocks.size(); b++)
            for (int s : func.blocks[b].succs) preds[s].push_back(b);
        optional<CountedLoop> loop = loopAt(func, at, preds, taken, maxTimes);
        if (!loop) continue;

        size_t size = 0;
        bool varOutside = false;
        set<VReg> outside, inside;
        for (auto& [v, t] : func.params) outside.insert(v);
        for (size_t b = 0; b < func.blocks.size(); b++) {
            bool in = b >= loop->first && b <= loop->last;
            bool before = count(loop->before.begin(), loop->before.end(), b);
            for (auto& instr : func.blocks[b].instrs) {
                VOperands ops = operandsOf(instr);
                if (auto* l = get_if<BlockLeave>(&instr))
                    (in ? inside : outside).insert(l->expiredVars.begin(), l->expiredVars.end());
                for (VReg v : ops.reads) {
                    (in ? inside : outside).insert(v);
                    varOutside |= v == loop->var && !in && !before;
                }
                for (auto& [v, t] : ops.writes) {
                    (in ? inside : outside).insert(v);
                    varOutside |= v == loop->var && !in && !before;
                }
                // What becomes a constant or goes to another register is not counted.
                if (in && !holds_alternative<BlockEnter>(instr) && !holds_alternative<BlockLeave>(instr)
                        && !holds_alternative<MovImm>(instr) && !holds_alternative<Copy>(instr)
                        && !holds_alternative<DeclVar>(instr)) size++;
            }
        }
        if (varOutside || size * (loop->values.size() - 1) > maxSize) continue;
        for (VReg v : outside) inside.erase(v);
        inside.erase(loop->var);

        size_t left = func.blocks.size() - at;
        unroll(func, *loop, inside, taken);
        joinBlocks(func);
        at = func.blocks.size() > left ? func.blocks.size() - left : 0;
        any = true;
    }
    return any;
}
