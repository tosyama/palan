/// Register allocation: VProg -> RegMap.
///
/// @file PlnRegAlloc.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnRegAllocInternal.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <optional>
#include <set>

using namespace std;

// Visitor helper: overloaded{f1, f2, ...} dispatches std::visit to the matching overload.
// All VInstr types must be handled; omitting one causes a compile error.
template<class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
template<class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

pair<VReg, vector<VReg>> sharedOperands(const VInstr& instr)
{
    return std::visit(overloaded{
        [](const Add& a)      -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs, a.rhs}}; },
        [](const Sub& a)      -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs}}; },
        [](const Mul& a)      -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs, a.rhs}}; },
        [](const Div& a)      -> pair<VReg, vector<VReg>> {
            if (isFloat(a.type)) return {a.dst, {a.lhs}};
            return {-1, {}};
        },
        [](const BitAnd& a)   -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs, a.rhs}}; },
        [](const BitOr& a)    -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs, a.rhs}}; },
        [](const BitXor& a)   -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs, a.rhs}}; },
        [](const Neg& n)      -> pair<VReg, vector<VReg>> { return {n.dst, {n.src}}; },
        [](const BitNot& n)   -> pair<VReg, vector<VReg>> { return {n.dst, {n.src}}; },
        [](const ShiftImm& n) -> pair<VReg, vector<VReg>> { return {n.dst, {n.src}}; },
        [](const Copy& c)     -> pair<VReg, vector<VReg>> { return {c.dst, {c.src}}; },
        [](const PackArith& a) -> pair<VReg, vector<VReg>> {
            return {a.dst, a.op == PackOp::Sub || a.op == PackOp::Div ? vector<VReg>{a.lhs} : vector<VReg>{a.lhs, a.rhs}};
        },
        [](const PackKeep& k) -> pair<VReg, vector<VReg>> { return {k.dst, {k.lhs, k.rhs}}; },
        [](const PackSelect& s) -> pair<VReg, vector<VReg>> { return {s.dst, {s.lhs, s.rhs}}; },
        [](const PackAndNot& a) -> pair<VReg, vector<VReg>> { return {a.dst, {a.lhs}}; },
        [](const PackF32x2& p) -> pair<VReg, vector<VReg>> { return {p.dst, {p.lo}}; },
        [](const Abs& a)      -> pair<VReg, vector<VReg>> { return {a.dst, {a.src}}; },
        // In place, widening a uint32 takes no instruction.
        [](const Convert& c)  -> pair<VReg, vector<VReg>> {
            if (c.from == VRegType::Uint32 && intWidth(c.to) == 8 && !isFloat(c.to)) return {c.dst, {c.src}};
            return {-1, {}};
        },
        [](const auto&)       -> pair<VReg, vector<VReg>> { return {-1, {}}; },
    }, instr);
}

// Nothing when a folded load's address registers went to the stack: those
// loads are added to noFold, to be allocated again without folding them.
static std::optional<RegAllocResult> allocate(VFunc& func, const PlnTarget& target, bool release, set<VReg>& noFold)
{
    // The instructions numbered in block order; a live range is an interval of these numbers.
    vector<const VInstr*> code;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) code.push_back(&instr);

    // Step 1: Collect VReg metadata.
    map<VReg, VRegMeta> meta;
    set<VReg> params;
    for (auto& [vreg, type] : func.params) {
        meta[vreg].type = type;
        params.insert(vreg);
    }

    map<PhysReg, vector<int>> clobberedAt;  // register → instructions overwriting it, in order
    // What each instruction reads and writes, for the data-flow liveness.
    vector<vector<VReg>> reads(code.size()), writes(code.size());
    for (int i = 0; i < (int)code.size(); i++) {
        auto& instr = *code[i];
        // A return reads what it returns first, and a value whose range spans
        // it only on the page is not live after it.
        if (!holds_alternative<RetPln>(instr))
            for (auto& reg : target.clobbers(instr)) clobberedAt[reg].push_back(i);

        auto setDef = [&](VReg dst, VRegType type) {
            auto& m = meta[dst];
            m.def_idx = i;
            if (m.first_def < 0) m.first_def = i;
            m.type    = type;
            m.writes.push_back(i);
            m.accesses.push_back(i);
            writes[i].push_back(dst);
        };
        auto addUse = [&](VReg vreg) {
            meta[vreg].last_any_use = max(meta[vreg].last_any_use, i);
            meta[vreg].accesses.push_back(i);
            reads[i].push_back(vreg);
        };
        // argRegs is the integer/pointer arg register table for this call kind
        // (CallC/CallPln use target.intArgs, CallSys uses target.syscallArgs -- on x86
        // they differ at slot 4: %rcx vs %r10). A slot that lands on an emitter
        // scratch register (target.scratch) is read like any operand, as is an
        // out-of-table slot.
        auto addCallArgs = [&](const vector<VReg>& args, const vector<PhysReg>& argRegs,
                               const vector<StructArgSpan>& spans) {
            vector<VRegType> types;
            for (auto vr : args)
                types.push_back(meta.count(vr) ? meta[vr].type : VRegType::Int64);
            vector<int> slots = placeCallArgs(types, spans, (int)argRegs.size(), (int)target.floatArgs.size());
            for (size_t k = 0; k < args.size(); k++) {
                VReg vr = args[k];
                // Float args go to XMM registers, not intArgs. Track only liveness.
                bool in_table = !isFloat(types[k]) && slots[k] >= 0;
                bool is_scratch = in_table && find(target.scratch.begin(), target.scratch.end(),
                                                     argRegs[slots[k]]) != target.scratch.end();
                if (in_table && !is_scratch) {
                    meta[vr].call_uses.push_back(i);
                    reads[i].push_back(vr);
                } else
                    addUse(vr);
            }
        };

        VOperands ops = operandsOf(instr);
        auto* mv = get_if<Mov>(&instr);
        // The first write of a variable whose unread initializer was removed defines it.
        if (mv && (meta[mv->dst].first_def >= 0 || params.count(mv->dst))) {
            // Mov copies src into dst (the variable's canonical VReg), ending
            // dst's previous value. dst's live range still covers the Mov, so
            // no other value holds its register there.
            addUse(mv->src);
            auto& m = meta[mv->dst];
            m.last_any_use = max(m.last_any_use, i);
            m.accesses.push_back(i);
            m.writes.push_back(i);
            writes[i].push_back(mv->dst);
            continue;
        }
        if (auto* cm = get_if<CMov>(&instr)) {
            // Like Mov, but dst's previous value stays when the comparison is false,
            // so it is read here too.
            addUse(cm->src);
            addUse(cm->lhs);
            addUse(cm->rhs);
            addUse(cm->dst);
            meta[cm->dst].writes.push_back(i);
            writes[i].push_back(cm->dst);
            continue;
        }
        for (auto& [dst, type] : ops.writes) setDef(dst, type);
        if (auto* c = get_if<CallC>(&instr)) {
            if (c->callee) addUse(*c->callee);
            addCallArgs(c->args, target.intArgs, c->structArgs);
        } else if (auto* c = get_if<CallPln>(&instr)) {
            addCallArgs(c->args, target.intArgs, {});
        } else if (auto* c = get_if<CallSys>(&instr)) {
            addCallArgs(c->args, target.syscallArgs, {});
        } else {
            for (VReg v : ops.reads) addUse(v);
        }
        if (auto* r = get_if<RetPln>(&instr))
            for (VReg vr : r->rets) meta[vr].isRetValue = true;
        if (holds_alternative<InitVar>(instr) || holds_alternative<InitVarF>(instr) || holds_alternative<DeclVar>(instr))
            meta[ops.writes[0].first].isVar = true;
        // Taking a local's address forces it to a stable stack slot for the
        // rest of its lifetime, exactly like an InitVar-declared variable —
        // reuse the isVar mechanism rather than a second forced-stack path.
        if (auto* ll = get_if<LeaLocal>(&instr))
            meta[ll->local].isVar = meta[ll->local].addrTaken = true;
    }

    // A value loaded and read only by the next instruction, in an operand that
    // instruction may read from memory, is left where it was loaded from: its
    // address registers are read there instead, and live up to it.
    struct Fold { VReg base, index = -1; int scale = 1, offset = 0, at = -1; };
    map<VReg, Fold> folds;
    set<VReg> frameAddrs;
    for (const VInstr* instr : code)
        if (auto* fa = get_if<FrameAddr>(instr)) frameAddrs.insert(fa->dst);
    {
        vector<char> blockEnd(code.size(), 0);
        int n = 0;
        for (auto& b : func.blocks) { n += b.instrs.size(); if (n > 0) blockEnd[n - 1] = 1; }
        // Whether the instruction may read v, of the type it was loaded as, from memory.
        auto readsFromMemory = [&](int i, VReg v, VRegType t) {
            if (isX87(t)) return false;
            auto bin = [&](VReg lhs, VReg rhs, VRegType type) { return type == t && (lhs == v || rhs == v); };
            return std::visit(overloaded{
                [&](const Add& a)     { return bin(a.lhs, a.rhs, a.type); },
                [&](const Sub& a)     { return bin(a.lhs, a.rhs, a.type); },
                [&](const Mul& a)     { return bin(a.lhs, a.rhs, a.type); },
                [&](const MulHigh& a) { return bin(a.lhs, a.rhs, a.type); },
                [&](const Div& a)     { return bin(a.lhs, a.rhs, a.type); },
                [&](const Mod& a)     { return bin(a.lhs, a.rhs, a.type); },
                [&](const BitAnd& a)  { return bin(a.lhs, a.rhs, a.type); },
                [&](const BitOr& a)   { return bin(a.lhs, a.rhs, a.type); },
                [&](const BitXor& a)  { return bin(a.lhs, a.rhs, a.type); },
                [&](const Cmp& c)     { return bin(c.lhs, c.rhs, c.type); },
                [&](const CmpJmp& c)  { return bin(c.lhs, c.rhs, c.type); },
                [&](const Convert& c) { return c.src == v && c.from == t && !isX87(c.to); },
                [&](const Abs& a)     { return a.src == v && a.type == t; },
                [&](const Sqrt& s)    { return s.src == v && s.type == t; },
                [](const auto&)       { return false; },
            }, *code[i]);
        };
        for (int i = 0; i + 1 < (int)code.size(); i++) {
            if (blockEnd[i]) continue;
            VReg v;
            VRegType t;
            Fold f;
            if (auto* l = get_if<DerefLoad>(code[i])) {
                v = l->dst; t = l->type; f = {l->ptr, -1, 1, l->offset};
            } else if (auto* l = get_if<DerefLoadIdx>(code[i])) {
                if (l->scale != 1 && l->scale != 2 && l->scale != 4 && l->scale != 8) continue;
                v = l->dst; t = l->type; f = {l->base, l->idx, l->scale, l->offset};
            } else continue;
            const VRegMeta& m = meta[v];
            // An address-taken variable's address register is on the stack
            // anyway, and a frame block's address is named in place.
            if (meta[f.base].addrTaken || (f.index >= 0 && meta[f.index].addrTaken)
                    || frameAddrs.count(f.base) || (f.index >= 0 && frameAddrs.count(f.index))) continue;
            if (noFold.count(v) || m.isVar || m.addrTaken || m.isRetValue || !m.call_uses.empty()
                    || m.accesses != vector<int>{i, i + 1} || !readsFromMemory(i + 1, v, t))
                continue;
            f.at = i;
            folds[v] = f;
            for (VReg r : {f.base, f.index}) {
                if (r < 0) continue;
                meta[r].last_any_use = max(meta[r].last_any_use, i + 1);
                meta[r].accesses.push_back(i + 1);
                reads[i + 1].push_back(r);
            }
        }
    }

    // Whether an instruction strictly between `from` and `to` overwrites the register:
    // the one at `to` reads its operands before it writes.
    auto clobbered = [&](PhysReg reg, int from, int to) {
        auto it = clobberedAt.find(reg);
        if (it == clobberedAt.end()) return false;
        auto next = upper_bound(it->second.begin(), it->second.end(), from);
        return next != it->second.end() && *next < to;
    };

    // Liveness by backward data-flow over the blocks. A value's live range is
    // one interval of instruction numbers: its definition to the last point it
    // is live, whether read there or live across the end of a block.
    int nb = func.blocks.size();
    vector<int> blockStart(nb + 1);
    for (int b = 0; b < nb; b++) blockStart[b + 1] = blockStart[b] + func.blocks[b].instrs.size();
    VReg maxVReg = -1;
    for (auto& [vreg, m] : meta) maxVReg = max(maxVReg, vreg);
    int words = (maxVReg + 64) / 64;
    using Bits = vector<uint64_t>;
    auto has = [](const Bits& s, VReg v) { return (s[v / 64] >> (v % 64)) & 1; };
    auto add = [](Bits& s, VReg v) { s[v / 64] |= uint64_t(1) << (v % 64); };
    vector<Bits> use(nb, Bits(words)), def(nb, Bits(words)), liveIn(nb, Bits(words)), liveOut(nb, Bits(words));
    for (int b = 0; b < nb; b++) {
        for (int i = blockStart[b]; i < blockStart[b + 1]; i++) {
            for (VReg v : reads[i]) if (!has(def[b], v)) add(use[b], v);
            for (VReg v : writes[i]) add(def[b], v);
        }
    }
    for (bool changed = true; changed; ) {
        changed = false;
        for (int b = nb - 1; b >= 0; b--) {
            Bits out(words);
            for (int sb : func.blocks[b].succs)
                for (int w = 0; w < words; w++) out[w] |= liveIn[sb][w];
            for (int w = 0; w < words; w++) {
                uint64_t in = use[b][w] | (out[w] & ~def[b][w]);
                if (in != liveIn[b][w] || out[w] != liveOut[b][w]) changed = true;
                liveIn[b][w] = in;
                liveOut[b][w] = out[w];
            }
        }
    }
    for (auto& [vreg, m] : meta) {
        m.live_end = m.last_any_use;
        for (int ci : m.call_uses) m.live_end = max(m.live_end, ci);
        for (int b = 0; b < nb; b++) {
            if (has(liveOut[b], vreg) && blockStart[b + 1] > blockStart[b])
                m.live_end = max(m.live_end, blockStart[b + 1] - 1);
            if (has(liveIn[b], vreg) && blockStart[b] < (int)code.size()) {
                m.live_end = max(m.live_end, blockStart[b]);
                if (m.first_def > blockStart[b]) m.first_def = blockStart[b];
            }
        }
    }

    // Loops: a back edge goes to a block dominating its source; the loop is
    // the blocks reaching the source without passing that header. Static
    // estimate of how often an instruction runs: x10 per loop around it.
    vector<vector<int>> preds(nb);
    for (int b = 0; b < nb; b++)
        for (int sb : func.blocks[b].succs) preds[sb].push_back(b);
    vector<vector<char>> dom(nb, vector<char>(nb, 1));
    vector<char> reached(nb, 0);
    if (nb) {
        vector<int> work = {0};
        reached[0] = 1;
        while (!work.empty()) {
            int b = work.back(); work.pop_back();
            for (int sb : func.blocks[b].succs) if (!reached[sb]) { reached[sb] = 1; work.push_back(sb); }
        }
        dom[0].assign(nb, 0);
        dom[0][0] = 1;
    }
    for (bool changed = true; changed; ) {
        changed = false;
        for (int b = 1; b < nb; b++) {
            if (!reached[b]) continue;
            vector<char> d(nb, 1);
            for (int p : preds[b])
                if (reached[p])
                    for (int k = 0; k < nb; k++) d[k] &= dom[p][k];
            d[b] = 1;
            if (d != dom[b]) { dom[b] = move(d); changed = true; }
        }
    }
    map<int, vector<char>> loops;  // header → the blocks of its loop
    for (int b = 0; b < nb; b++) {
        if (!reached[b]) continue;
        for (int h : func.blocks[b].succs) {
            if (!dom[b][h]) continue;
            auto& body = loops.try_emplace(h, vector<char>(nb, 0)).first->second;
            body[h] = 1;
            vector<int> work;
            if (!body[b]) { body[b] = 1; work.push_back(b); }
            while (!work.empty()) {
                int x = work.back(); work.pop_back();
                for (int p : preds[x]) if (reached[p] && !body[p]) { body[p] = 1; work.push_back(p); }
            }
        }
    }
    vector<double> weight(code.size(), 1.0);
    for (auto& [h, body] : loops)
        for (int b = 0; b < nb; b++)
            if (body[b])
                for (int i = blockStart[b]; i < blockStart[b + 1]; i++) weight[i] *= 10;

    auto sharedOperands = [&](int i) -> pair<VReg, vector<VReg>> {
        if (i < 0) return {-1, {}};
        return ::sharedOperands(*code[i]);
    };
    // Whether d, defined where o dies, may take o's register.
    auto mayShare = [&](VReg d, VReg o) {
        int i = meta[d].first_def;
        if (i < 0 || meta[o].live_end != i || d == o) return false;
        auto [dst, ops] = sharedOperands(i);
        return dst == d && find(ops.begin(), ops.end(), o) != ops.end();
    };
    // Whether the instruction reads the values it takes before it overwrites
    // any register, moving them as a set.
    auto readsFirst = [&](int i) {
        return i >= 0 && (holds_alternative<CallC>(*code[i]) || holds_alternative<CallPln>(*code[i])
                          || holds_alternative<CallSys>(*code[i]) || holds_alternative<RetPln>(*code[i]));
    };
    auto isCall = [&](int i) { return readsFirst(i) && !holds_alternative<RetPln>(*code[i]); };
    // Whether d, defined where o dies, may take o's register: as a two-address
    // operand, or as a call's result, which the call writes after reading its operands.
    auto mayReuse = [&](VReg d, VReg o) {
        int i = meta[d].first_def;
        if (mayShare(d, o)) return true;
        return i >= 0 && meta[o].live_end == i && isCall(i)
            && find(writes[i].begin(), writes[i].end(), d) != writes[i].end();
    };
    // The register a call's value comes back in.
    auto resultReg = [&](VReg v) -> PhysReg {
        int i = meta[v].first_def;
        if (i < 0) return NoReg;
        auto pick = [&](const vector<VReg>& dsts, const vector<PhysReg>& regs) {
            size_t k = find(dsts.begin(), dsts.end(), v) - dsts.begin();
            // Else the call starts a block v is live into.
            return k < dsts.size() ? regs[k] : NoReg;
        };
        if (auto* c = get_if<CallC>(code[i])) return pick(c->dsts, target.retRegs(c->retTypes, true));
        if (auto* c = get_if<CallPln>(code[i])) return pick(c->dsts, target.retRegs(c->retTypes, c->sysvRet));
        return NoReg;
    };
    // The register the instruction where v dies, a call or a return, takes it in.
    auto useReg = [&](VReg v) -> PhysReg {
        int e = meta[v].live_end;
        if (e < 0) return NoReg;
        if (auto* r = get_if<RetPln>(code[e])) {
            vector<PhysReg> regs = target.retRegs(r->types, r->sysvRet);
            size_t j = find(r->rets.begin(), r->rets.end(), v) - r->rets.begin();
            assert(j < r->rets.size());  // a return reads only its values
            return regs[j];
        }
        const vector<VReg>* args = nullptr;
        vector<StructArgSpan> spans;
        const vector<PhysReg>* argRegs = &target.intArgs;
        if (auto* c = get_if<CallC>(code[e])) { args = &c->args; spans = c->structArgs; }
        else if (auto* c = get_if<CallPln>(code[e])) args = &c->args;
        else if (auto* c = get_if<CallSys>(code[e])) { args = &c->args; argRegs = &target.syscallArgs; }
        if (!args) return NoReg;
        vector<VRegType> types;
        for (VReg a : *args) types.push_back(meta[a].type);
        vector<int> slots = placeCallArgs(types, spans, (int)argRegs->size(), (int)target.floatArgs.size());
        for (size_t k = 0; k < args->size(); k++)
            if ((*args)[k] == v && slots[k] >= 0)
                return isFloat(types[k]) ? target.floatArgs[slots[k]] : (*argRegs)[slots[k]];
        return NoReg;
    };
    auto indexOf = [](const vector<PhysReg>& regs, PhysReg r) {
        auto it = find(regs.begin(), regs.end(), r);
        return it == regs.end() ? -1 : int(it - regs.begin());
    };
    // Registers a value would rather take, so that a move to or from it goes
    // away: a call's value comes back in one, a dying operand's may be shared,
    // and a call or return takes its value in one.
    auto hints = [&](VReg v, const map<VReg, PhysReg>& assigned) {
        vector<PhysReg> regs;
        if (PhysReg r = resultReg(v); r != NoReg) regs.push_back(r);
        auto [dst, ops] = sharedOperands(meta[v].first_def);
        if (dst == v)
            for (VReg o : ops) {
                auto it = assigned.find(o);
                if (it != assigned.end() && mayShare(v, o)) regs.push_back(it->second);
            }
        if (PhysReg r = useReg(v); r != NoReg) regs.push_back(r);
        // A register more of them name removes more moves.
        vector<PhysReg> order;
        for (PhysReg r : regs)
            if (find(order.begin(), order.end(), r) == order.end()) order.push_back(r);
        stable_sort(order.begin(), order.end(), [&](PhysReg a, PhysReg b) {
            return count(regs.begin(), regs.end(), a) > count(regs.begin(), regs.end(), b);
        });
        return order;
    };

    // Step 2: Assign physical registers or stack slots.
    RegMap result;

    // The variable a value is moved into, when it and each value it leads to
    // there are read by nothing else, each by the next step as an operand that
    // step may share, and the variable is not read from the value's definition
    // (but by it, as the operand it may share) to the move: the value may take
    // the variable's register, so `i + 1 -> i` adds in place.
    auto movedInto = [&](VReg v) -> VReg {
        const VRegMeta& m = meta[v];
        int def = m.first_def;
        if (def < 0) return -1;
        const Mov* mv = nullptr;
        for (VReg cur = v; !mv;) {
            const VRegMeta& cm = meta[cur];
            int end = cm.live_end;
            if (cm.writes.size() != 1 || cm.accesses.size() != 2 || end <= cm.first_def) return -1;
            if (auto* x = get_if<Mov>(code[end]); x && x->src == cur && x->dst != cur) {
                mv = x;
                continue;
            }
            auto [dst, ops] = sharedOperands(end);
            if (dst < 0 || meta[dst].first_def != end || find(ops.begin(), ops.end(), cur) == ops.end()) return -1;
            // Of two values a step may take in place, the one defined first
            // lives on with the other; only the latter may take the register.
            for (VReg o : ops) {
                auto in = result.find(o);
                if (o != cur && meta[o].first_def > def && (in == result.end() || !in->second.inPlace())) return -1;
            }
            cur = dst;
        }
        int end = meta[mv->src].live_end;
        if (inXmm(m.type) != inXmm(meta[mv->dst].type)) return -1;
        if (upper_bound(blockStart.begin(), blockStart.end(), def) != upper_bound(blockStart.begin(), blockStart.end(), end))
            return -1;
        // reads, not accesses: a call's arguments are only there.
        for (int i = def + 1; i < end; i++)
            if (find(reads[i].begin(), reads[i].end(), mv->dst) != reads[i].end()
                    || find(writes[i].begin(), writes[i].end(), mv->dst) != writes[i].end())
                return -1;
        if (find(reads[def].begin(), reads[def].end(), mv->dst) != reads[def].end()) {
            auto [dst, ops] = sharedOperands(def);
            if (dst != v || find(ops.begin(), ops.end(), mv->dst) == ops.end()) return -1;
        }
        return mv->dst;
    };

    // Whether o rests over v's live range: read last where v is defined and
    // written before it is read again, though o's own range, one interval, goes on
    // past v's. Where that ended, the register would count as free under v.
    auto restsOver = [&](VReg o, VReg v) {
        int def = meta[v].first_def, end = meta[v].live_end;
        if (def < 0 || meta[o].live_end <= end) return false;
        int b = upper_bound(blockStart.begin(), blockStart.end(), def) - blockStart.begin() - 1;
        if (end >= blockStart[b + 1]) return false;
        auto in = [&](const vector<VReg>& vs) { return find(vs.begin(), vs.end(), o) != vs.end(); };
        if (in(writes[def])) return false;
        for (int i = def + 1; i < blockStart[b + 1]; i++) {
            if (in(reads[i])) return false;
            if (in(writes[i])) return i > end;
        }
        return !has(liveOut[b], o);
    };

    // A constant every reader takes as an operand in place takes no register:
    // an integer is an immediate, a float is read at its label. With no live
    // range to keep, readers anywhere take it.
    {
        // Each operand the instruction reads and whether it may be the
        // constant in place: an immediate (imm) or a float in memory.
        auto operands = [&](int i, bool imm, VRegType t) -> vector<pair<VReg, bool>> {
            auto same = [&](VRegType type) { return type == t; };
            auto bin = [&](VReg lhs, VReg rhs, VRegType type, bool lhsOk, bool rhsOk) -> vector<pair<VReg, bool>> {
                return {{lhs, same(type) && lhsOk}, {rhs, same(type) && rhsOk}};
            };
            auto all = [](const vector<VReg>& vs, bool ok) {
                vector<pair<VReg, bool>> r;
                for (VReg v : vs) r.push_back({v, ok});
                return r;
            };
            using Ops = vector<pair<VReg, bool>>;
            return std::visit(overloaded{
                [&](const Add& a)    -> Ops { return bin(a.lhs, a.rhs, a.type, true, true); },
                [&](const Sub& a)    -> Ops { return bin(a.lhs, a.rhs, a.type, true, true); },
                // imulb has no two-operand form; the emitter extends both operands.
                [&](const Mul& a)    -> Ops { bool ok = !imm || intWidth(a.type) > 1; return bin(a.lhs, a.rhs, a.type, ok, ok); },
                // An integer divisor is an operand no immediate may be; a narrow dividend is extended.
                [&](const Div& a)    -> Ops { return bin(a.lhs, a.rhs, a.type, !imm || intWidth(a.type) >= 4, !imm); },
                // The multiplier is an operand no immediate may be.
                [&](const MulHigh& a) -> Ops { return bin(a.lhs, a.rhs, a.type, true, !imm); },
                [&](const Mod& a)    -> Ops { return bin(a.lhs, a.rhs, a.type, !imm || intWidth(a.type) >= 4, !imm); },
                [&](const BitAnd& a) -> Ops { return bin(a.lhs, a.rhs, a.type, true, true); },
                [&](const BitOr& a)  -> Ops { return bin(a.lhs, a.rhs, a.type, true, true); },
                [&](const BitXor& a) -> Ops { return bin(a.lhs, a.rhs, a.type, true, true); },
                [&](const Cmp& c)    -> Ops { return bin(c.lhs, c.rhs, c.type, true, true); },
                [&](const CmpJmp& c) -> Ops { return bin(c.lhs, c.rhs, c.type, true, true); },
                [&](const CMov& c)   -> Ops {
                    Ops r = bin(c.lhs, c.rhs, c.cmpType, true, true);
                    r.push_back({c.src, imm && same(c.type)});
                    r.push_back({c.dst, false});
                    return r;
                }, // LCOV_EXCL_LINE
                [&](const Shift& h)  -> Ops { return bin(h.lhs, h.rhs, h.type, imm, imm); },
                [&](const Neg& n)    -> Ops { return {{n.src, imm && same(n.type)}}; },
                [&](const BitNot& n) -> Ops { return {{n.src, imm && same(n.type)}}; },
                [&](const ShiftImm& n) -> Ops { return {{n.src, imm && same(n.type)}}; },
                [&](const Convert& c) -> Ops { return {{c.src, !imm && c.from == t && !isX87(c.to)}}; },
                [&](const Abs& a)    -> Ops { return {{a.src, !imm && same(a.type)}}; },
                [&](const Sqrt& s)   -> Ops { return {{s.src, !imm && same(s.type)}}; },
                [&](const Mov& m)    -> Ops { return {{m.src, same(m.type)}}; },
                [&](const Copy& m)   -> Ops { return {{m.src, same(m.type)}}; },
                [&](const DerefStore& d) -> Ops { return {{d.ptr, false}, {d.src, same(d.type)}}; },
                [&](const DerefStoreIdx& d) -> Ops { return {{d.base, false}, {d.idx, false}, {d.src, same(d.type)}}; },
                [&](const DerefUpdate& d) -> Ops {
                    Ops r{{d.ptr, false}, {d.src, imm && same(d.type)}};
                    if (d.idx >= 0) r.push_back({d.idx, false});
                    return r;
                }, // LCOV_EXCL_LINE -- only exception cleanup is attributed here
                [&](const CallC& c)  -> Ops {
                    Ops r = all(c.args, true);
                    if (c.callee) r.push_back({*c.callee, false});
                    return r;
                },
                [&](const CallPln& c) -> Ops { return all(c.args, true); },
                [&](const CallSys& c) -> Ops { return all(c.args, imm); },
                [&](const RetPln& r) -> Ops { return all(r.rets, true); },
                [](const auto&)      -> Ops { return {}; },
            }, *code[i]);
        };
        // An address the instruction reads as an element's base only.
        auto readsAsBase = [](const VInstr& instr, VReg v) {
            if (auto* l = get_if<DerefLoadIdx>(&instr)) return l->base == v;
            if (auto* s = get_if<DerefStoreIdx>(&instr)) return s->base == v && s->src != v;
            if (auto* a = get_if<CalcAddrIdx>(&instr)) return a->base == v;
            auto* u = get_if<DerefUpdate>(&instr);
            return u && u->ptr == v;
        };
        vector<vector<int>> readersOf(maxVReg + 1);
        for (int i = 0; i < (int)code.size(); i++)
            for (VReg v : reads[i])
                if (readersOf[v].empty() || readersOf[v].back() != i) readersOf[v].push_back(i);
        for (int i = 0; i < (int)code.size(); i++) {
            PhysLoc loc{NoReg, VRegType::Int64};
            VReg v;
            auto asImm = [&](VReg dst, VRegType type, long long value) {
                // On 64 bits an immediate is a sign-extended 32 bits.
                if (intWidth(type) == 8 && (value < INT32_MIN || value > INT32_MAX)) return false;
                v = dst;
                loc.type = type;
                loc.isImm = true;
                loc.imm = value;
                return true;
            };
            if (auto* m = get_if<MovImm>(code[i])) {
                if (!asImm(m->dst, m->type, m->value)) continue;
            } else if (auto* m = get_if<InitVar>(code[i])) {
                if (!asImm(m->dst, m->type, m->imm)) continue;
            } else if (auto* fa = get_if<FrameAddr>(code[i])) {
                if (meta[fa->dst].writes != vector<int>{i} || readersOf[fa->dst].empty()) continue;
                bool ok = true;
                for (int r : readersOf[fa->dst]) {
                    auto* l = get_if<DerefLoad>(code[r]);
                    auto* s = get_if<DerefStore>(code[r]);
                    auto* ca = get_if<CalcAddr>(code[r]);
                    ok = ok && ((l && l->ptr == fa->dst) || (s && s->ptr == fa->dst && s->src != fa->dst)
                                || (ca && ca->ptr == fa->dst) || readsAsBase(*code[r], fa->dst));
                }
                if (!ok) continue;
                PhysLoc at{NoReg, VRegType::Ptr64};
                at.frameBlock = fa->block;
                result[fa->dst] = at;
                continue;
            } else if (auto* f = get_if<InitVarF>(code[i])) {
                if (isX87(f->type)) continue;
                v = f->dst;
                loc.type = f->type;
                loc.memLabel = f->label;
            } else continue;
            const VRegMeta& m = meta[v];
            if (m.addrTaken || m.writes != vector<int>{i} || readersOf[v].empty()) continue;
            bool ok = true;
            for (int r : readersOf[v]) {
                bool seen = false;
                for (auto& [o, accepts] : operands(r, loc.isImm, loc.type))
                    if (o == v) { seen = true; ok = ok && accepts; }
                ok = ok && seen;
            }
            if (ok) result[v] = loc;
        }
    }

    int stack_bytes = 0;  // bytes consumed below the frame base so far

    static auto sizeOfType = [](VRegType type) -> int {
        switch (type) {
            case VRegType::Int8:   return 1;
            case VRegType::Int16:  return 2;
            case VRegType::Int32:  return 4;
            case VRegType::Float32: return 4;
            case VRegType::Float80: return 16;
            case VRegType::Vec128:  return 16;
            default:               return 8;  // Int64, Ptr64, Float64
        }
    };

    static auto alignUp = [](int v, int align) {
        return (v + align - 1) / align * align;
    };

    // size → stackOffset → the latest live_end of the VRegs placed there. A slot may
    // be shared by several VRegs, so all of them must have expired before reuse.
    map<int, map<int, int>> slotEnds;

    auto allocStackSlot = [&](VReg vreg, VRegType type) {
        int size    = sizeOfType(type);
        stack_bytes = alignUp(stack_bytes, size) + size;
        result[vreg] = PhysLoc{NoReg, type, -stack_bytes}; // LCOV_EXCL_BR_LINE
        slotEnds[size][-stack_bytes] = meta[vreg].live_end;
    };

    // For temporary VRegs (non-variable, non-return-value, no call args): reuse an expired
    // stack slot of the same size if one exists, otherwise allocate a fresh slot.
    auto allocTempStackSlot = [&](VReg vreg, VRegType type, int def_idx) {
        for (auto& [offset, max_end] : slotEnds[sizeOfType(type)]) {
            if (max_end < def_idx) {
                result[vreg] = PhysLoc{NoReg, type, offset}; // LCOV_EXCL_BR_LINE
                max_end = std::max(max_end, meta[vreg].live_end);
                return;
            }
        }
        allocStackSlot(vreg, type);
    };

    auto allocStack = [&](VReg vreg, VRegType type) {
        const VRegMeta& vm = meta[vreg];
        if (!vm.isVar && !vm.isRetValue && vm.call_uses.empty()) {
            allocTempStackSlot(vreg, type, vm.first_def);
        } else {
            allocStackSlot(vreg, type);
        }
    };

    // Integer values not bound to a register their instructions name; they are
    // given registers together, once all are known (below).
    vector<VReg> intCands;
    set<VReg> queued;
    auto allocIntRegOrStack = [&](VReg vreg, VRegType type) {
        // Float VRegs cannot use integer callee-saved registers; always spill to stack.
        if (inXmm(type) || isX87(type)) allocStack(vreg, type);
        else if (queued.insert(vreg).second) intCands.push_back(vreg);
    };

    // Pre-bind parameters to argument registers, each class in its own
    // sequence (SysV), overflow of either class to the caller's stack in order.
    // A parameter whose argument register is clobbered within its live range
    // moves to a callee-saved register or the stack at entry.
    auto readsUpperHalf = [&](VReg v) {
        for (int i = 0; i < (int)code.size(); i++) {
            const VInstr& instr = *code[i];
            if (auto* l = get_if<DerefLoadIdx>(&instr); l && l->idx == v) return true;
            if (auto* st = get_if<DerefStoreIdx>(&instr); st && st->idx == v) return true;
            if (auto* c = get_if<CalcAddrIdx>(&instr); c && c->idx == v) return true;
            if (auto* c = get_if<Convert>(&instr); c && c->src == v && intWidth(c->to) == 8) return true;
        }
        return false;
    };
    vector<tuple<PhysReg, VReg, VRegType>> pendingParamCopies;
    map<VReg, PhysReg> floatParamRegs;  // float params arriving in XMM arg regs
    vector<VRegType> paramTypes;
    for (auto& [vreg, type] : func.params) paramTypes.push_back(type);
    vector<int> paramSlots = placeCallArgs(paramTypes, {}, (int)target.intArgs.size(), (int)target.floatArgs.size());
    int paramStackBytes;
    vector<int> paramOffsets = placeStackArgs(paramTypes, {}, paramSlots, paramStackBytes);
    for (size_t pi = 0; pi < func.params.size(); pi++) {
        auto& [vreg, type] = func.params[pi];
        if (paramSlots[pi] < 0) {
            // Stack parameter: passed by caller above the frame base, from 16.
            // The caller's stack is stable across all calls within this function.
            result[vreg] = PhysLoc{NoReg, type, 16 + paramOffsets[pi]}; // LCOV_EXCL_BR_LINE
            continue;
        }
        if (isFloat(type)) {
            floatParamRegs[vreg] = target.floatArgs[paramSlots[pi]];
            continue;
        }
        PhysReg argReg = target.intArgs[paramSlots[pi]];

        if (clobbered(argReg, -1, meta[vreg].live_end)) {
            allocIntRegOrStack(vreg, type);
            pendingParamCopies.push_back({argReg, vreg, type});
        } else {
            result[vreg] = PhysLoc{argReg, type}; // LCOV_EXCL_BR_LINE
            // A C caller leaves the upper half of a uint32's register undefined;
            // only an index and a widening read it, a 32-bit move clearing it elsewhere.
            if (type == VRegType::Uint32 && readsUpperHalf(vreg)) pendingParamCopies.push_back({argReg, vreg, type});
        }
    }

    // A call's integer value read only by the arithmetic right after it is read
    // there from the register it came back in, which the emitter reads before
    // it uses that register as its scratch.
    for (auto& [vreg, m] : meta) {
        int def = m.first_def;
        if (def < 0 || m.writes.size() != 1 || m.accesses.size() != 2 || m.live_end != def + 1
                || isFloat(m.type) || isX87(m.type) || !m.call_uses.empty() || m.isRetValue)
            continue;
        // Not reached today, as a call's value crossing a block boundary is first
        // moved into a variable; another path into the block would find %rax broken.
        if (upper_bound(blockStart.begin(), blockStart.end(), def) != upper_bound(blockStart.begin(), blockStart.end(), def + 1))
            continue; // LCOV_EXCL_LINE
        auto* c = get_if<CallPln>(code[def]);
        auto* cc = get_if<CallC>(code[def]);
        if ((c ? c->dsts.size() : cc ? cc->dsts.size() : 0) != 1) continue;
        const VInstr& next = *code[def + 1];
        if (!holds_alternative<Add>(next) && !holds_alternative<Sub>(next) && !holds_alternative<BitAnd>(next)
                && !holds_alternative<BitOr>(next) && !holds_alternative<BitXor>(next))
            continue;
        PhysReg r = resultReg(vreg);
        if (find(target.intAlloc.begin(), target.intAlloc.end(), r) != target.intAlloc.end()) continue;
        result[vreg] = PhysLoc{r, m.type}; // LCOV_EXCL_BR_LINE
    }

    // Float VRegs take XMM registers where estimated cheaper than the stack:
    // the stack costs every access; a register costs, for a value living across
    // a call (XMM registers are all caller-saved), a store to its home slot
    // after each write and a reload after each such call. Linear scan; when
    // registers run short, the densest values keep them, as with integers.
    map<int, vector<VReg>> storesAfter, reloadsAfter;
    vector<int> floatClobbers;  // instructions overwriting some register of floatAlloc
    for (auto& reg : target.floatAlloc) {
        auto it = clobberedAt.find(reg);
        if (it != clobberedAt.end()) floatClobbers.insert(floatClobbers.end(), it->second.begin(), it->second.end());
    }
    sort(floatClobbers.begin(), floatClobbers.end());
    floatClobbers.erase(unique(floatClobbers.begin(), floatClobbers.end()), floatClobbers.end());
    vector<tuple<PhysReg, VReg, VRegType>> homeParamCopies;
    {
        struct Cand {
            VReg vr; int start, end; double gain; vector<int> crossed; int reg = -1;
            double density() const { return gain / (end - start + 1); }
        };
        vector<Cand> cands;
        auto paramToStack = [&](VReg vr) {
            allocStackSlot(vr, meta[vr].type);
            pendingParamCopies.push_back({floatParamRegs[vr], vr, meta[vr].type});
        };
        for (auto& [vreg, m] : meta) {
            if (!inXmm(m.type) || result.count(vreg) || folds.count(vreg)) continue;
            bool is_param = floatParamRegs.count(vreg);
            int start = is_param ? -1 : m.first_def;
            if (m.addrTaken || m.live_end <= start) {
                if (is_param && m.live_end > start) paramToStack(vreg);
                continue;
            }
            double stack_cost = 0, reg_cost = 0;
            for (int a : m.accesses) stack_cost += weight[a];
            vector<int> crossed;
            for (int c : floatClobbers)
                if (start < c && c < m.live_end) crossed.push_back(c);
            if (!crossed.empty()) {
                for (int w : m.writes) reg_cost += weight[w];
                if (is_param) reg_cost += 1;
                for (int c : crossed) reg_cost += weight[c];
            }
            if (reg_cost < stack_cost)
                cands.push_back({vreg, start, m.live_end, stack_cost - reg_cost, crossed});
            else if (is_param)
                paramToStack(vreg);
        }
        stable_sort(cands.begin(), cands.end(),
                    [](const Cand& a, const Cand& b) { return a.start < b.start; });
        // floatAlloc, then floatCallerAlloc: a value in one of the latter
        // never moves out of the way of a clobber, so lives across none.
        vector<PhysReg> regs = target.floatAlloc;
        int nHomed = regs.size();
        regs.insert(regs.end(), target.floatCallerAlloc.begin(), target.floatCallerAlloc.end());
        vector<int> owner(regs.size(), -1);  // cands index holding each reg
        map<VReg, PhysReg> assigned;
        auto freeFor = [&](int r, const Cand& c) {
            if (owner[r] < 0) return true;
            const Cand& o = cands[owner[r]];
            // Strictly before: an operand dying at this instruction is still read by it.
            return o.reg == r && (o.end < c.start || (o.end == c.start && mayReuse(c.vr, o.vr)));
        };
        // A parameter arrives with the others at entry, so keeps only its own.
        auto fits = [&](int r, const Cand& c) {
            if (r < nHomed) return true;
            if (c.start < 0 && floatParamRegs.at(c.vr) != regs[r]) return false;
            int to = readsFirst(c.end) ? c.end : c.end + 1;
            return c.crossed.empty() && !clobbered(regs[r], c.start, to);
        };
        map<VReg, int> candOf;
        for (int k = 0; k < (int)cands.size(); k++) candOf[cands[k].vr] = k;
        // A value moved into a variable holds the variable's register without
        // owning it. Not across a call: the variable's reload after it would
        // overwrite the value.
        map<int, vector<int>> partners;
        // Nor does a value computed from another that then rests own the register
        // it takes: such values, and who owns it. Integers are not lent one, as
        // nothing got faster by it.
        map<VReg, int> lentBy;
        auto lent = [&](int o, const Cand& c) {
            return any_of(partners[o].begin(), partners[o].end(), [&](int p) {
                const Cand& h = cands[p];
                return lentBy.count(h.vr) && (h.end > c.start || (h.end == c.start && !mayReuse(c.vr, h.vr)));
            });
        };
        auto restingOwner = [&](const Cand& c) -> int {
            auto [dst, ops] = sharedOperands(meta[c.vr].first_def);
            if (dst != c.vr || !c.crossed.empty()) return -1;
            for (VReg v : ops) {
                if (!candOf.count(v)) continue;
                auto l = lentBy.find(v);
                int o = l != lentBy.end() ? l->second : candOf[v];
                if (cands[o].reg >= 0 && cands[o].vr != c.vr && restsOver(cands[o].vr, c.vr) && !lent(o, c)) return o;
            }
            return -1;
        };
        auto share = [&](int k, int o) {
            cands[k].reg = cands[o].reg;
            assigned[cands[k].vr] = regs[cands[o].reg];
            partners[o].push_back(k);
        };
        for (int k = 0; k < (int)cands.size(); k++) {
            Cand& c = cands[k];
            if (VReg v = movedInto(c.vr); v >= 0 && c.crossed.empty() && candOf.count(v)) {
                int o = candOf[v];
                if (cands[o].reg >= 0 && !lent(o, c)) {
                    share(k, o);
                    continue;
                }
            }
            if (int o = restingOwner(c); o >= 0) {
                share(k, o);
                lentBy[c.vr] = o;
                continue;
            }
            int pick = -1;
            for (PhysReg h : hints(c.vr, assigned)) {
                int r = indexOf(regs, h);
                if (r >= 0 && freeFor(r, c) && fits(r, c)) { pick = r; break; }
            }
            for (int r = nHomed; pick < 0 && r < (int)regs.size(); r++)
                if (freeFor(r, c) && fits(r, c)) pick = r;
            for (int r = 0; pick < 0 && r < nHomed; r++)
                if (freeFor(r, c)) pick = r;
            if (pick < 0) {
                for (int r = 0; r < (int)regs.size(); r++)
                    if (owner[r] >= 0 && fits(r, c)
                            && (pick < 0 || cands[owner[r]].density() < cands[owner[pick]].density())) pick = r;
                if (pick < 0 || cands[owner[pick]].density() >= c.density()) continue;
                for (int o : partners[owner[pick]]) {
                    assigned.erase(cands[o].vr);
                    lentBy.erase(cands[o].vr);
                    cands[o].reg = -1;
                }
                assigned.erase(cands[owner[pick]].vr);
                cands[owner[pick]].reg = -1;
            }
            owner[pick] = k;
            c.reg = pick;
            assigned[c.vr] = regs[pick];
        }
        for (auto& c : cands) {
            const VRegMeta& m = meta[c.vr];
            auto pit = floatParamRegs.find(c.vr);
            if (c.reg < 0) {
                if (pit != floatParamRegs.end()) paramToStack(c.vr);
                continue;  // a variable goes to Pass B, a temp to the stack below
            }
            PhysLoc loc{regs[c.reg], m.type};
            if (!c.crossed.empty() && c.reg < nHomed) {
                int size = sizeOfType(m.type);
                stack_bytes = alignUp(stack_bytes, size) + size;
                loc.homeOffset = -stack_bytes;
                for (int w : m.writes) storesAfter[w].push_back(c.vr);
                for (int ci : c.crossed) reloadsAfter[ci].push_back(c.vr);
            }
            result[c.vr] = loc;
            if (pit != floatParamRegs.end()) {
                pendingParamCopies.push_back({pit->second, c.vr, m.type});
                if (loc.homeOffset)
                    homeParamCopies.push_back({pit->second, c.vr, m.type});
            }
        }
    }

    // Count how many vregs are return values (to detect multi-return)
    int numRetValues = 0;
    for (auto& [vreg, m] : meta)
        if (m.isRetValue) numRetValues++;

    for (auto& [vreg, m] : meta) {
        if (result.count(vreg) || queued.count(vreg)) continue;  // already placed (e.g., param pre-binding)
        if (folds.count(vreg)) continue;
        if (m.addrTaken) continue;  // Pass B allocates it to the stack

        bool is_flt = inXmm(m.type) || isX87(m.type);
        if (m.isRetValue && numRetValues == 1 && !is_flt && m.call_uses.empty()) {
            PhysReg ret = target.retRegs({m.type}, false)[0];
            if (!clobbered(ret, m.first_def, m.live_end)) {
                result[vreg] = PhysLoc{ret, m.type}; // LCOV_EXCL_BR_LINE
            } else {
                allocIntRegOrStack(vreg, m.type);
            }
        } else if (m.isRetValue || m.last_any_use >= 0 || !m.call_uses.empty()) {
            allocIntRegOrStack(vreg, m.type);
        }
        // else: dead — no allocation needed
    }

    // Linear scan: a value takes a caller-saved register of target.intAlloc that
    // nothing in its live range clobbers, else a callee-saved one. A register
    // frees when its value's live range ends, so values that do not overlap
    // share it. When registers run short, the values accessed most per
    // instruction of their live range (weighted by loop depth) keep them: one
    // living long gives way to the short ones of a loop that reads it little.
    vector<PhysReg> usedCallee, loopRegs;  // loopRegs: those a loop may use without a new save
    {
        struct Cand {
            VReg vr; int start, end; double gain; int reg = -1; bool callee = false;
            double density() const { return gain / (end - start + 1); }
        };
        // Caller-saved registers taken only as a value's hint: an argument
        // register the emitter keeps for itself elsewhere (%rdx on x86).
        vector<PhysReg> callerRegs = target.intAlloc;
        auto addHintOnly = [&](const vector<PhysReg>& argRegs) {
            for (PhysReg r : argRegs)
                if (find(callerRegs.begin(), callerRegs.end(), r) == callerRegs.end()
                        && find(target.scratch.begin(), target.scratch.end(), r) == target.scratch.end()
                        && find(target.calleeSaved.begin(), target.calleeSaved.end(), r) == target.calleeSaved.end())
                    callerRegs.push_back(r);
        };
        addHintOnly(target.intArgs);
        addHintOnly(target.syscallArgs);
        const int numAlloc = target.intAlloc.size();
        // Values already bound to a register, as the live ranges holding it.
        map<PhysReg, vector<VReg>> bound;
        map<VReg, PhysReg> assigned;
        for (auto& [vr, loc] : result)
            if (!loc.isStack()) {
                bound[loc.reg].push_back(vr);
                assigned[vr] = loc.reg;
            }
        // Only argument and return registers are bound so far, and no calling
        // convention passes or returns a value in a callee-saved register.
        for (PhysReg r : target.calleeSaved) assert(!bound.count(r));
        vector<Cand> cands;
        for (VReg vr : intCands) {
            const VRegMeta& m = meta[vr];
            double gain = 0;
            for (int a : m.accesses) gain += weight[a];
            for (int a : m.call_uses) gain += weight[a];
            cands.push_back({vr, m.first_def, m.live_end, gain});
        }
        stable_sort(cands.begin(), cands.end(),
                    [](const Cand& a, const Cand& b) { return a.start < b.start; });
        auto apart = [&](VReg a, VReg b) {
            const VRegMeta& ma = meta[a];
            const VRegMeta& mb = meta[b];
            return ma.live_end < mb.first_def || mb.live_end < ma.first_def
                || mayReuse(a, b) || mayReuse(b, a);
        };
        // An instruction both reading the value and clobbering the register may
        // clobber it before the read, unless it moves what it reads as a set.
        // A parameter is moved at entry together with others, so stays out.
        auto callerFits = [&](PhysReg reg, const Cand& c) {
            int to = readsFirst(c.end) ? c.end : c.end + 1;
            if (c.start < 0 || clobbered(reg, c.start, to)) return false;
            for (VReg b : bound[reg])
                if (!apart(b, c.vr)) return false;
            return true;
        };
        vector<int> callerOwner(callerRegs.size(), -1);
        vector<int> owner(target.calleeSaved.size(), -1);  // cands index holding each reg
        vector<bool> used(target.calleeSaved.size(), false);
        auto freeFor = [&](const vector<int>& owners, int r, const Cand& c) {
            if (owners[r] < 0) return true;
            const Cand& o = cands[owners[r]];
            // Strictly before: an operand dying at this instruction is still read by it.
            return o.end < c.start || (o.end == c.start && mayReuse(c.vr, o.vr));
        };
        auto callerFree = [&](int r, const Cand& c) {
            return freeFor(callerOwner, r, c) && callerFits(callerRegs[r], c);
        };
        auto calleeFree = [&](int r, const Cand& c) { return freeFor(owner, r, c); };
        map<VReg, int> candOf;
        for (int k = 0; k < (int)cands.size(); k++) candOf[cands[k].vr] = k;
        // A value moved into a variable holds the variable's register without
        // owning it, the variable owning it around it; a parameter bound to its
        // register owns it throughout.
        auto partnerOf = [&](const Cand& c) -> int {
            VReg v = movedInto(c.vr);
            return v >= 0 && candOf.count(v) ? candOf[v] : -1;
        };
        // The register of a bound variable c may share, as partnerOf's do.
        auto boundPartnerReg = [&](const Cand& c) -> int {
            VReg v = movedInto(c.vr);
            if (v < 0 || candOf.count(v) || !assigned.count(v)) return -1;
            PhysReg reg = assigned.at(v);
            int r = indexOf(callerRegs, reg);
            int to = readsFirst(c.end) ? c.end : c.end + 1;
            if (r < 0 || clobbered(reg, c.start, to)) return -1;
            for (VReg b : bound[reg])
                if (b != v && !apart(b, c.vr)) return -1;
            return r;
        };
        map<int, vector<int>> partners;  // a variable's cands index -> those sharing its register
        auto evict = [&](int o) {
            assigned.erase(cands[o].vr);
            cands[o].reg = -1;
            for (int p : partners[o]) {
                assigned.erase(cands[p].vr);
                cands[p].reg = -1;
            }
        };
        for (int k = 0; k < (int)cands.size(); k++) {
            Cand& c = cands[k];
            if (int v = partnerOf(c); v >= 0 && cands[v].reg >= 0) {
                c.reg = cands[v].reg;
                c.callee = cands[v].callee;
                assigned[c.vr] = assigned.at(cands[v].vr);
                partners[v].push_back(k);
                continue;
            }
            if (int r = boundPartnerReg(c); r >= 0) {
                c.reg = r;
                assigned[c.vr] = callerRegs[r];
                continue;
            }
            int pick = -1;
            bool callee = false;
            for (PhysReg h : hints(c.vr, assigned)) {
                int r = indexOf(callerRegs, h);
                if (r >= 0 && callerFree(r, c)) { pick = r; break; }
                r = indexOf(target.calleeSaved, h);
                if (r >= 0 && calleeFree(r, c)) { pick = r; callee = true; break; }
            }
            for (int r = 0; pick < 0 && r < numAlloc; r++)
                if (callerFree(r, c)) pick = r;
            for (int r = 0; pick < 0 && r < (int)owner.size(); r++)
                if (calleeFree(r, c)) { pick = r; callee = true; }
            if (pick < 0) {
                // A caller-saved register's value would otherwise keep it to its end,
                // through loops that never read it.
                auto lighter = [&](const vector<int>& owners, int r) {
                    return pick < 0 || cands[owners[r]].density() < cands[(callee ? owner : callerOwner)[pick]].density();
                };
                for (int r = 0; r < (int)owner.size(); r++)
                    if (lighter(owner, r)) { pick = r; callee = true; }
                for (int r = 0; r < numAlloc; r++)
                    if (callerOwner[r] >= 0 && callerFits(callerRegs[r], c) && lighter(callerOwner, r)) {
                        pick = r;
                        callee = false;
                    }
                vector<int>& owners = callee ? owner : callerOwner;
                if (pick < 0 || cands[owners[pick]].density() >= c.density()) continue;
                evict(owners[pick]);
            }
            (callee ? owner : callerOwner)[pick] = k;
            c.reg = pick;
            c.callee = callee;
            assigned[c.vr] = callee ? target.calleeSaved[pick] : callerRegs[pick];
        }
        for (auto& c : cands) {
            VRegType type = meta[c.vr].type;
            if (c.reg < 0) {
                allocStack(c.vr, type);
            } else if (!c.callee) {
                result[c.vr] = PhysLoc{callerRegs[c.reg], type}; // LCOV_EXCL_BR_LINE
            } else {
                result[c.vr] = PhysLoc{target.calleeSaved[c.reg], type}; // LCOV_EXCL_BR_LINE
                used[c.reg] = true;
            }
        }
        for (int r = 0; r < (int)used.size(); r++)
            if (used[r]) usedCallee.push_back(target.calleeSaved[r]);
        loopRegs = callerRegs;
        loopRegs.insert(loopRegs.end(), usedCallee.begin(), usedCallee.end());
    }

    // Pass B: assign stack slots to isVar VRegs in instruction-definition order,
    // reusing freed slots via freePool. isVar is set either by InitVar/InitVarF
    // (literal-initialized locals) or by LeaLocal (address-taken locals,
    // regardless of how they were initialized) -- both funnel through this same
    // forced-stack path rather than each needing their own mechanism.
    {
        map<int, vector<int>> freePool;  // size(bytes) -> available offsets

        // Group isVar VRegs by the instruction index that defines them, so they're
        // allocated in the same order they're created, matching the freePool
        // release ordering driven by BlockLeave.expiredVars below.
        map<int, vector<VReg>> varsByDefIdx;
        // A declaration nothing else touches, as of a constant no longer read,
        // needs no home.
        for (auto& [vreg, m] : meta)
            if (m.isVar && m.def_idx >= 0
                    && !(m.accesses.size() == 1 && !m.addrTaken && holds_alternative<DeclVar>(*code[m.def_idx])))
                varsByDefIdx[m.def_idx].push_back(vreg);

        auto allocInitVar = [&](VReg dst, VRegType type) {
            if (result.count(dst)) return;  // already handled in Pass A
            int sz     = sizeOfType(type);
            auto& pool = freePool[sz];
            if (!pool.empty()) {
                int off = pool.back();
                pool.pop_back();
                result[dst] = PhysLoc{NoReg, type, off}; // LCOV_EXCL_BR_LINE
            } else {
                allocStackSlot(dst, type);
            }
        };

        for (int i = 0; i < (int)code.size(); i++) {
            auto it = varsByDefIdx.find(i);
            if (it != varsByDefIdx.end())
                for (VReg vr : it->second)
                    allocInitVar(vr, meta[vr].type);
            if (auto* bl = std::get_if<BlockLeave>(code[i])) {
                for (VReg vr : bl->expiredVars) {
                    if (result.count(vr) && result[vr].isStack() && !result[vr].inPlace())
                        freePool[sizeOfType(result[vr].type)].push_back(result[vr].stackOffset);
                }
            }
        }
    }

    // A folded load's address register on the stack may yet be kept in a
    // register over its loop; if it is not, the renaming of this attempt
    // is undone for the next.
    auto addressOnStack = [&](const Fold& f) {
        return result.at(f.base).isStack() || (f.index >= 0 && result.at(f.index).isStack());
    };
    optional<vector<VBlock>> before;
    if (release && any_of(folds.begin(), folds.end(), [&](auto& vf) { return addressOnStack(vf.second); }))
        before = func.blocks;

    BlockMoves moves;
    if (release)
        reloadBeforeLoops(func, target, loopRegs, loops, meta, result,
                          [&](int b, VReg v) { return bool(has(liveIn[b], v)); }, moves);

    size_t unfolded = noFold.size();
    for (auto& [v, f] : folds) {
        if (auto* l = get_if<DerefLoad>(code[f.at])) f.base = l->ptr;
        else if (auto* l = get_if<DerefLoadIdx>(code[f.at])) { f.base = l->base; f.index = l->idx; }
        if (addressOnStack(f)) {
            noFold.insert(v);
            continue;
        }
        PhysLoc loc{NoReg, meta[v].type};
        loc.memBase = result.at(f.base).reg;
        loc.memIndex = f.index < 0 ? NoReg : result.at(f.index).reg;
        loc.memScale = f.scale;
        loc.memOffset = f.offset;
        result[v] = loc;
    }
    if (noFold.size() != unfolded) {
        if (before) func.blocks = std::move(*before);
        return std::nullopt;
    }

    // Reserve stack slots at the top of the frame to save any callee-saved
    // registers that were allocated.  Shift existing stack slot offsets down to
    // make room, then include the save area in stack_bytes.
    int k = usedCallee.size();
    if (k > 0) {
        int save_area = k * 8;
        for (auto& [vreg, loc] : result) {
            if (loc.isStack() && !loc.inPlace() && loc.stackOffset < 0)
                loc.stackOffset -= save_area;
            if (loc.homeOffset < 0)
                loc.homeOffset -= save_area;
        }
        stack_bytes += save_area;
    }

    // Frame blocks go below everything already placed, so the callee-saved
    // shift above cannot break their alignment; the frame base itself is 16-byte aligned.
    vector<int> frameBlockOffsets;
    for (auto& b : func.frameBlocks) {
        assert(b.align > 0 && b.align <= 16 && 16 % b.align == 0);
        int s = stack_bytes + b.size;
        while (s % b.align != 0) s++;
        frameBlockOffsets.push_back(-s);
        stack_bytes = s;
    }

    // Align frame size for ABI compliance: the frame base is 16-byte aligned,
    // so a call made below a frame of a multiple of 16 is too.
    int frameSize = alignUp(stack_bytes, 16);

    // The moves the placements need go into the code: parameters off their
    // argument registers at entry, a homed value's store after each write and
    // its reload after each call it lives across.
    vector<VInstr> entry;
    for (auto& [argReg, vreg, ptype] : pendingParamCopies)
        entry.push_back(ParamIn{argReg, vreg, ptype});
    for (auto& [argReg, vreg, ptype] : homeParamCopies)
        entry.push_back(ParamIn{argReg, vreg, ptype, true});
    vector<PhysReg> callClobbers = target.clobbers(CallC{});
    int n = 0;
    for (size_t b = 0; b < func.blocks.size(); b++) {
        vector<VInstr> instrs = b == 0 ? move(entry) : vector<VInstr>{};
        instrs.insert(instrs.end(), moves.atStart[b].begin(), moves.atStart[b].end());
        for (auto& instr : func.blocks[b].instrs) {
            // A square root calls its fallback only on its rare path, which
            // keeps the values a call would overwrite itself.
            if (auto* s = get_if<Sqrt>(&instr)) {
                set<PhysReg> regs;
                for (auto& [vr, loc] : result)
                    if (vr != s->dst && !loc.isStack() && meta[vr].first_def < n && meta[vr].live_end > n
                            && find(callClobbers.begin(), callClobbers.end(), loc.reg) != callClobbers.end())
                        regs.insert(loc.reg);
                s->saved.assign(regs.begin(), regs.end());
            }
            instrs.push_back(move(instr));
            if (auto it = storesAfter.find(n); it != storesAfter.end())
                for (VReg v : it->second) instrs.push_back(SaveHome{v});
            if (auto it = reloadsAfter.find(n); it != reloadsAfter.end())
                for (VReg v : it->second) instrs.push_back(LoadHome{v});
            n++;
        }
        instrs.insert(!instrs.empty() && endsBlock(instrs.back()) ? instrs.end() - 1 : instrs.end(),
                      moves.atEnd[b].begin(), moves.atEnd[b].end());
        func.blocks[b].instrs = move(instrs);
    }

    return RegAllocResult{move(result), frameSize, move(usedCallee), move(frameBlockOffsets)};
} // LCOV_EXCL_BR_LINE

// The loads whose address registers go to the stack are few, so allocating
// again without folding them costs little.
RegAllocResult allocateRegisters(VFunc& func, const PlnTarget& target, bool release)
{
    set<VReg> noFold;
    for (;;)
        if (auto r = allocate(func, target, release, noFold)) return std::move(*r);
}
