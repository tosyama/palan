/// Transforms of jumps and branches.
///
/// @file PlnVBranch.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransformInternal.h"
#include <algorithm>
#include <cstdint>
#include <map>
#include <set>

using namespace std;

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

    // x & y compared with 0, and read by nothing else, is a test of x by y.
    map<VReg, int> defs = defCounts(func);
    set<VReg> zero;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* m = get_if<MovImm>(&instr); m && m->value == 0 && defs[m->dst] == 1) zero.insert(m->dst);
    for (auto& b : func.blocks) {
        auto* cj = b.instrs.empty() ? nullptr : get_if<CmpJmp>(&b.instrs.back());
        if (!cj || (cj->op != "==" && cj->op != "!=") || !isIntType(cj->type) || !zero.count(cj->rhs)
                || reads[cj->lhs] != 1)
            continue;
        size_t k = b.instrs.size() - 1;
        auto writesLhs = [&](const VInstr& i) {
            for (auto& [v, t] : operandsOf(i).writes) if (v == cj->lhs) return true;
            return false;
        };
        while (k-- > 0 && !writesLhs(b.instrs[k])) {}
        if (k == SIZE_MAX || !holds_alternative<BitAnd>(b.instrs[k])) continue;
        BitAnd a = get<BitAnd>(b.instrs[k]);
        // What it tests must still hold the values it was anded from.
        bool changed = false;
        for (size_t i = k + 1; i + 1 < b.instrs.size(); i++)
            for (auto& [v, t] : operandsOf(b.instrs[i]).writes) changed |= v == a.lhs || v == a.rhs;
        if (changed) continue;
        cj->lhs = a.lhs;
        cj->rhs = a.rhs;
        cj->test = true;
        b.instrs.erase(b.instrs.begin() + k);
    }
}

// Where a path leads through the start of a block, up to the conditional jump
// that ends it, with the variables it updates on the way.
struct ThreadedPath {
    bool taken;  // the jump, or what follows it
    vector<VInstr> updates;
};

// Follows the block by what is known at its start. None unless all of it is
// known and nothing it computes is read elsewhere.
static optional<ThreadedPath> threadThrough(const VBlock& block, map<VReg, unsigned long long> known,
                                            const map<VReg, int>& defs, const map<VReg, int>& reads,
                                            const set<VReg>& taken)
{
    ThreadedPath path;
    map<VReg, VReg> copyOf;
    set<VReg> unread;  // computed here, to be read here
    auto read = [&](VReg v) -> optional<unsigned long long> {
        unread.erase(v);
        auto it = known.find(v);
        if (it == known.end()) return nullopt;
        return it->second;
    };
    auto compute = [&](VReg v, optional<unsigned long long> value) {
        auto once = [&](const map<VReg, int>& counts) { auto it = counts.find(v); return it != counts.end() && it->second == 1; };
        if (!value || !once(defs) || !once(reads)) return false;
        known[v] = *value;
        unread.insert(v);
        return true;
    };
    for (auto& instr : block.instrs) {
        if (auto* c = get_if<Copy>(&instr)) {
            if (!isIntType(c->type) || !compute(c->dst, read(c->src))) return nullopt;
            auto from = copyOf.find(c->src);
            copyOf[c->dst] = from == copyOf.end() ? c->src : from->second;
        } else if (auto* i = get_if<MovImm>(&instr)) {
            if (!isIntType(i->type) || !compute(i->dst, i->value)) return nullopt;
            copyOf[i->dst] = -1;
        } else if (auto* m = get_if<Mov>(&instr)) {
            auto value = read(m->src);
            if (!value || !isIntType(m->type) || taken.count(m->dst)) return nullopt;
            Mov update = *m;
            if (auto from = copyOf.find(m->src); from != copyOf.end()) update.src = from->second;
            auto changed = [&](const VInstr& u) { return get<Mov>(u).dst == update.src && update.src != m->src; };
            if (update.src < 0 || any_of(path.updates.begin(), path.updates.end(), changed)) return nullopt;
            known[m->dst] = *value;
            path.updates.push_back(update);
        } else if (auto* c = get_if<Cmp>(&instr)) {
            auto a = read(c->lhs), b = read(c->rhs);
            if (!a || !b || !isIntType(c->type)) return nullopt;
            if (!compute(c->dst, compared(c->op, wrapTo(*a, c->type), wrapTo(*b, c->type), isSignedInt(c->type)))) return nullopt;
        } else if (auto* j = get_if<CondJmp>(&instr)) {
            auto cond = read(j->cond);
            if (!cond || !unread.empty()) return nullopt;
            path.taken = (*cond == 0) == j->jumpIfZero;
            return path;
        } else if (!holds_alternative<BlockEnter>(instr) && !holds_alternative<BlockLeave>(instr)) {
            return nullopt;
        }
    }
    return nullopt;
}

void threadJumps(VFunc& func)
{
    set<VReg> taken = addrTakenLocals(func);
    map<VReg, int> defs = defCounts(func), reads;
    map<string, size_t> at;
    for (size_t b = 0; b < func.blocks.size(); b++) {
        if (!func.blocks[b].label.empty()) at[func.blocks[b].label] = b;
        for (auto& instr : func.blocks[b].instrs)
            for (VReg v : operandsOf(instr).reads) reads[v]++;
    }

    // The integers known at the end of each block: set in it, or in the
    // blocks before it that it is reached only by falling from.
    map<VReg, unsigned long long> known;
    int added = 0;
    for (size_t b = 0; b < func.blocks.size(); b++) {
        VBlock& blk = func.blocks[b];
        bool fallsIn = b > 0 && blk.label.empty() && !func.blocks[b - 1].instrs.empty()
                    && !holds_alternative<Jmp>(func.blocks[b - 1].instrs.back())
                    && !holds_alternative<RetPln>(func.blocks[b - 1].instrs.back());
        if (!fallsIn) known.clear();
        for (auto& instr : blk.instrs) {
            optional<pair<VReg, unsigned long long>> value;
            if (auto* i = get_if<InitVar>(&instr); i && isIntType(i->type)) value = {{i->dst, wrapTo(i->imm, i->type)}};
            else if (auto* m = get_if<MovImm>(&instr); m && isIntType(m->type)) value = {{m->dst, wrapTo(m->value, m->type)}};
            else if (auto* c = get_if<Copy>(&instr); c && known.count(c->src)) value = {{c->dst, known[c->src]}};
            else if (auto* m = get_if<Mov>(&instr); m && known.count(m->src)) value = {{m->dst, known[m->src]}};
            for (auto& [v, t] : operandsOf(instr).writes) known.erase(v);
            if (value && !taken.count(value->first)) known.insert(*value);
        }

        // A block ends going one way, or with a jump and the block after it.
        VInstr* last = blk.instrs.empty() ? nullptr : &blk.instrs.back();
        auto* jmp = last ? get_if<Jmp>(last) : nullptr;
        auto* cond = last ? get_if<CondJmp>(last) : nullptr;
        if (last && !jmp && !cond && endsBlock(*last)) continue;
        if (!jmp && !cond && b + 1 >= func.blocks.size()) continue;
        size_t t = jmp ? at.at(jmp->label) : cond ? at.at(cond->label) : b + 1;
        auto path = threadThrough(func.blocks[t], known, defs, reads, taken);
        // What only the jump's way updates has no place before the jump.
        if (!path || (cond && !path->updates.empty())) continue;
        string to;
        if (path->taken) {
            to = get<CondJmp>(func.blocks[t].instrs.back()).label;
        } else {
            if (t + 1 >= func.blocks.size()) continue;
            string& next = func.blocks[t + 1].label;
            if (next.empty()) {
                next = ".Lthr." + func.name + "." + to_string(added++);
                at[next] = t + 1;
            }
            to = next;
        }
        if (cond) {
            cond->label = to;
            continue;
        }
        if (jmp) blk.instrs.pop_back();
        blk.instrs.insert(blk.instrs.end(), path->updates.begin(), path->updates.end());
        blk.instrs.push_back(Jmp{to});
    }
    dropUnreachableBlocks(func);
}

void straightenJumps(VFunc& func)
{
    auto labelOf = [](VInstr& instr) -> string* {
        if (auto* j = get_if<Jmp>(&instr)) return &j->label;
        if (auto* c = get_if<CondJmp>(&instr)) return &c->label;
        if (auto* c = get_if<CmpJmp>(&instr)) return &c->label;
        return nullptr;
    };
    auto& blocks = func.blocks;
    map<string, size_t> at;
    for (size_t b = 0; b < blocks.size(); b++)
        if (!blocks[b].label.empty()) at[blocks[b].label] = b;
    // A block that does nothing but jump: a scope's markers emit nothing, and
    // with no variables ending it frees no stack slot either.
    auto onlyJmp = [&](size_t b) -> Jmp* {
        if (b == 0 || b >= blocks.size() || blocks[b].instrs.empty()) return nullptr;
        auto& instrs = blocks[b].instrs;
        for (size_t k = 0; k + 1 < instrs.size(); k++) {
            auto* l = get_if<BlockLeave>(&instrs[k]);
            if (!holds_alternative<BlockEnter>(instrs[k]) && (!l || !l->expiredVars.empty())) return nullptr;
        }
        return get_if<Jmp>(&instrs.back());
    };
    map<string, int> refs;
    for (auto& blk : blocks) {
        string* l = blk.instrs.empty() ? nullptr : labelOf(blk.instrs.back());
        if (!l) continue;
        // A cycle of jumps only would run forever as written; it stays.
        for (size_t n = 0; n < blocks.size(); n++) {
            Jmp* j = onlyJmp(at.at(*l));
            if (!j || j->label == *l) break;
            *l = j->label;
        }
        refs[*l]++;
    }
    // A conditional jump over a block that only jumps goes there itself, negated.
    for (size_t b = 0; b + 2 < blocks.size(); b++) {
        if (blocks[b].instrs.empty()) continue;
        VInstr& last = blocks[b].instrs.back();
        auto* c = get_if<CondJmp>(&last);
        auto* cj = get_if<CmpJmp>(&last);
        if (!c && !cj) continue;
        Jmp* over = onlyJmp(b + 1);
        string& label = *labelOf(last);
        if (!over || (!blocks[b + 1].label.empty() && refs[blocks[b + 1].label]) || blocks[b + 2].label != label)
            continue;
        if (c) c->jumpIfZero = !c->jumpIfZero;
        else cj->jumpIfFalse = !cj->jumpIfFalse;
        refs[label]--;
        label = over->label;
        blocks.erase(blocks.begin() + b + 1);
    }
    for (size_t b = 0; b + 1 < blocks.size(); b++) {
        auto* j = blocks[b].instrs.empty() ? nullptr : get_if<Jmp>(&blocks[b].instrs.back());
        if (j && blocks[b + 1].label == j->label) blocks[b].instrs.pop_back();
    }
    func.linkBlocks();
}

void duplicateLoopTails(VFunc& func)
{
    // A copy saves one jump each time the branch runs; a larger tail would
    // cost more in code than the jump does.
    const size_t maxTail = 4;
    auto& blocks = func.blocks;
    map<string, size_t> at;
    for (size_t b = 0; b < blocks.size(); b++)
        if (!blocks[b].label.empty()) at[blocks[b].label] = b;
    auto backTo = [&](const VInstr& last, size_t from) -> bool {
        const string* l = nullptr;
        if (auto* c = get_if<CondJmp>(&last)) l = &c->label;
        else if (auto* c = get_if<CmpJmp>(&last)) l = &c->label;
        return l && at.count(*l) && at.at(*l) <= from;
    };
    // A value the tail defines and reads alone is the copy's own: allocation
    // takes a value defined once to the variable it is moved into.
    map<VReg, int> defs = defCounts(func), reads;
    VReg next = 0;
    for (auto& [v, t] : func.params) next = max(next, v + 1);
    for (auto& blk : blocks)
        for (auto& i : blk.instrs) {
            VOperands ops = operandsOf(i);
            for (VReg v : ops.reads) { reads[v]++; next = max(next, v + 1); }
            for (auto& [v, t] : ops.writes) next = max(next, v + 1);
        }
    auto ownCopy = [&](size_t first, size_t last, vector<VInstr>& copy) {
        map<VReg, int> inTail;
        for (size_t t = first; t <= last; t++)
            for (auto& i : blocks[t].instrs)
                for (VReg v : operandsOf(i).reads) inTail[v]++;
        map<VReg, VReg> to;
        for (auto& i : copy) {
            renameReads(i, to);
            if (holds_alternative<Mov>(i) || holds_alternative<CMov>(i)) continue;
            visit([&](auto& x) {
                if constexpr (requires { x.dst = 0; })
                    if (defs[x.dst] == 1 && reads[x.dst] == inTail[x.dst]) x.dst = to[x.dst] = next++;
            }, i);
        }
    };
    const map<string, bool> heads = func.loopHeads();
    int added = 0;
    for (size_t b = 0; b < blocks.size(); b++) {
        if (blocks[b].instrs.empty()) continue;
        auto* j = get_if<Jmp>(&blocks[b].instrs.back());
        if (!j || !at.count(j->label)) continue;
        size_t first = at.at(j->label), last = first, size = 0;
        bool found = false;
        for (; last < blocks.size() && size <= maxTail; last++) {
            for (auto& i : blocks[last].instrs)
                if (!holds_alternative<BlockEnter>(i) && !holds_alternative<BlockLeave>(i)) size++;
            const auto& instrs = blocks[last].instrs;
            if (!instrs.empty() && endsBlock(instrs.back())) {
                found = backTo(instrs.back(), first);
                break;
            }
        }
        // The jumping block in the tail would copy itself; past the end nothing follows.
        if (!found || size > maxTail || (b >= first && b <= last) || last + 1 >= blocks.size()) continue;
        string& exit = blocks[last + 1].label;
        if (exit.empty()) {
            exit = ".Ltail." + func.name + "." + to_string(added++);
            at[exit] = last + 1;
        }
        string exitLabel = exit;
        vector<VInstr> copy;
        for (size_t t = first; t <= last; t++)
            copy.insert(copy.end(), blocks[t].instrs.begin(), blocks[t].instrs.end());
        ownCopy(first, last, copy);
        auto& instrs = blocks[b].instrs;
        instrs.pop_back();
        instrs.insert(instrs.end(), copy.begin(), copy.end());
        // An outer loop's head right after is fallen into: one jump, not two.
        // An inner loop's is jumped to, over the padding that aligns it.
        const string& head = *jumpTarget(instrs.back());
        if (b + 1 < blocks.size() && blocks[b + 1].label == head && heads.at(head)) {
            if (auto* c = get_if<CondJmp>(&instrs.back())) {
                c->jumpIfZero = !c->jumpIfZero;
                c->label = exitLabel;
            } else if (auto* c = get_if<CmpJmp>(&instrs.back())) {
                c->jumpIfFalse = !c->jumpIfFalse;
                c->label = exitLabel;
            }
            continue;
        }
        // Its conditional jump ends the block; leaving the loop takes a block of its own.
        blocks.insert(blocks.begin() + b + 1, VBlock{"", {Jmp{exitLabel}}, {}}); // LCOV_EXCL_BR_LINE
        for (auto& [label, index] : at)
            if (index > b) index++;
        b++;
    }
    func.linkBlocks();
} // LCOV_EXCL_BR_LINE

void selectMoves(VFunc& func)
{
    map<string, int> jumpsTo;
    map<VReg, int> reads;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            visit([&](auto& i) {
                if constexpr (requires { i.label; }) jumpsTo[i.label]++;
            }, instr);
            for (VReg v : operandsOf(instr).reads) reads[v]++;
        }
    auto onlyFrom = [&](size_t b, const string& label) {
        return b < func.blocks.size() && func.blocks[b].label == label && jumpsTo[label] == 1;
    };
    map<VReg, int> defs = defCounts(func);
    // Each costs every time, whichever side the branch would have taken.
    const int maxSide = 4;
    auto computes = [](const VInstr& instr) {
        if (auto* c = get_if<Cmp>(&instr)) return isIntType(c->type);
        if (auto* c = get_if<Convert>(&instr)) return isIntType(c->from) && isIntType(c->to);
        return holds_alternative<Add>(instr) || holds_alternative<Sub>(instr) || holds_alternative<Mul>(instr)
            || holds_alternative<Neg>(instr) || holds_alternative<BitAnd>(instr) || holds_alternative<BitOr>(instr)
            || holds_alternative<BitXor>(instr) || holds_alternative<BitNot>(instr) || holds_alternative<Shift>(instr)
            || holds_alternative<ShiftImm>(instr) || holds_alternative<Copy>(instr);
    };
    // The moves of a side that only computes integer values read there alone
    // and moves values into integer variables; none if it does anything else.
    auto sideMoves = [&](size_t b, bool endsWithJmp) -> vector<const Mov*> {
        if (b >= func.blocks.size()) return {};
        auto& instrs = func.blocks[b].instrs;
        if (endsWithJmp && (instrs.empty() || !holds_alternative<Jmp>(instrs.back()))) return {};
        vector<const Mov*> moves;
        map<VReg, int> inSide;
        set<VReg> made;
        int size = 0;
        for (size_t k = 0; k + endsWithJmp < instrs.size(); k++) {
            const VInstr& instr = instrs[k];
            VOperands ops = operandsOf(instr);
            for (VReg v : ops.reads) inSide[v]++;
            if (auto* m = get_if<Mov>(&instr)) {
                if (!isIntType(m->type)) return {};
                moves.push_back(m);
                size++;
            } else if (holds_alternative<MovImm>(instr) || computes(instr)) {
                auto [v, type] = ops.writes.at(0);
                if (!isIntType(type) || defs[v] != 1) return {};
                made.insert(v);
                size += !holds_alternative<MovImm>(instr);
            } else if (holds_alternative<BlockEnter>(instr)) {
            } else if (auto* l = get_if<BlockLeave>(&instr); !l || !l->expiredVars.empty()) {
                return {};
            }
        }
        for (VReg v : made)
            if (reads[v] != inSide[v]) return {};
        if (size > maxSide) return {};
        return moves;
    };
    auto readIn = [](const VBlock& blk, VReg x) {
        for (auto& instr : blk.instrs)
            for (VReg v : operandsOf(instr).reads)
                if (v == x) return true;
        return false;
    };
    static const map<string, string> negated = {
        {"<", ">="}, {"<=", ">"}, {">", "<="}, {">=", "<"}, {"==", "!="}, {"!=", "=="} }; // LCOV_EXCL_BR_LINE
    // The side's instructions with its move made conditional, its jump left out.
    auto conditional = [](vector<VInstr>& to, vector<VInstr>& side, const CmpJmp& cj, const string& op) {
        for (auto& instr : side) {
            if (holds_alternative<Jmp>(instr)) continue;
            if (auto* m = get_if<Mov>(&instr))
                to.push_back(CMov{m->dst, m->src, op, cj.lhs, cj.rhs, cj.type, m->type}); // LCOV_EXCL_BR_LINE
            else
                to.push_back(move(instr));
        }
    };

    for (size_t b = 0; b < func.blocks.size(); b++) {
        for (;;) {
            auto& instrs = func.blocks[b].instrs;
            auto* cj = instrs.empty() ? nullptr : get_if<CmpJmp>(&instrs.back());
            if (!cj || !isIntType(cj->type) || cj->test) break;
            CmpJmp jump = *cj;
            // The side right after the jump runs when it is not taken.
            string fallOp = jump.jumpIfFalse ? jump.op : negated.at(jump.op);
            vector<VInstr> merged(instrs.begin(), instrs.end() - 1);
            size_t last;
            bool falls = b + 1 < func.blocks.size() && func.blocks[b + 1].label.empty();
            if (!falls) break;
            vector<const Mov*> moves = sideMoves(b + 1, false);
            // A move changing what the comparison reads goes last, as each
            // conditional move compares again.
            auto changesCompare = [&](const Mov* m) { return m->dst == jump.lhs || m->dst == jump.rhs; };
            if (!moves.empty() && onlyFrom(b + 2, jump.label)) {
                if (any_of(moves.begin(), moves.end() - 1, changesCompare)) break;
                conditional(merged, func.blocks[b + 1].instrs, jump, fallOp);
                last = b + 2;
            } else if (moves = sideMoves(b + 1, true); moves.size() == 1) {
                const Mov* then = moves[0];
                const string& end = get<Jmp>(func.blocks[b + 1].instrs.back()).label;
                vector<const Mov*> others = onlyFrom(b + 2, jump.label) ? sideMoves(b + 2, false) : vector<const Mov*>{};
                // The other side's move comes first, so it must not change what
                // the comparison and this side read.
                VReg x = then->dst;
                if (others.size() != 1 || others[0]->dst != x || others[0]->type != then->type || !onlyFrom(b + 3, end)
                        || readIn(func.blocks[b + 1], x) || changesCompare(then))
                    break;
                for (auto& instr : func.blocks[b + 2].instrs) merged.push_back(move(instr));
                conditional(merged, func.blocks[b + 1].instrs, jump, fallOp);
                last = b + 3;
            } else {
                break;
            }
            for (auto& instr : func.blocks[last].instrs) merged.push_back(move(instr));
            func.blocks[b].instrs = move(merged);
            func.blocks.erase(func.blocks.begin() + b + 1, func.blocks.begin() + last + 1);
        }
    }
    func.linkBlocks();
} // LCOV_EXCL_BR_LINE
