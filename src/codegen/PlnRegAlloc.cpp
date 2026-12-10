/// Register allocation: VProg -> RegMap.
///
/// @file PlnRegAlloc.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnRegAlloc.h"
#include <algorithm>
#include <cassert>

using namespace std;

// Visitor helper: overloaded{f1, f2, ...} dispatches std::visit to the matching overload.
// All VInstr types must be handled; omitting one causes a compile error.
template<class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
template<class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

RegAllocResult allocateRegisters(const VFunc& func, const PlnTarget& target)
{
    // Step 1: Collect VReg metadata.
    struct VRegMeta {
        VRegType type         = VRegType::Int64;
        int      def_idx      = -1;
        int      first_def    = -1;
        bool     isVar        = false;   // true if a declared variable (InitVar/InitVarF/DeclVar)
        bool     addrTaken    = false;
        vector<int> writes;              // instructions writing it (defs and Mov into it)
        vector<int> accesses;            // every operand occurrence, writes included
        int      last_any_use = -1;      // last use by non-call-argument instructions
        vector<pair<int,PhysReg>> call_uses; // (call_instr_idx, desired arg register)
        bool     isRetValue   = false;   // true if used by RetPln
        int      live_end     = -1;      // last instruction the value must survive to
    };
    map<VReg, VRegMeta> meta;
    for (auto& [vreg, type] : func.params)
        meta[vreg].type = type;

    map<PhysReg, vector<int>> clobberedAt;  // register → instructions overwriting it, in order
    map<string, int> label_idx;  // label name → instruction index (for loop detection)

    for (int i = 0; i < (int)func.instrs.size(); i++) {
        auto& instr = func.instrs[i];
        for (auto& reg : target.clobbers(instr)) clobberedAt[reg].push_back(i);

        auto setDef = [&](VReg dst, VRegType type) {
            auto& m = meta[dst];
            m.def_idx = i;
            if (m.first_def < 0) m.first_def = i;
            m.type    = type;
            m.writes.push_back(i);
            m.accesses.push_back(i);
        };
        auto addUse = [&](VReg vreg) {
            meta[vreg].last_any_use = max(meta[vreg].last_any_use, i);
            meta[vreg].accesses.push_back(i);
        };
        auto setBinOp = [&](VReg dst, VReg lhs, VReg rhs, VRegType type) {
            setDef(dst, type);
            addUse(lhs);
            addUse(rhs);
        };
        // argRegs is the integer/pointer arg register table for this call kind
        // (CallC/CallPln use target.intArgs, CallSys uses target.syscallArgs -- on x86
        // they differ at slot 4: %rcx vs %r10). A slot that lands on an emitter
        // scratch register (target.scratch) cannot be bound directly either, since
        // other instructions between this def and the call may clobber it --
        // it falls through to addUse, same as an out-of-table slot.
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
                if (in_table && !is_scratch)
                    meta[vr].call_uses.push_back({i, argRegs[slots[k]]});
                else
                    addUse(vr);
            }
        };

        std::visit(overloaded{
            [&](const LeaLabel& l)  { setDef(l.dst, l.type); },
            [&](const LoadGotAddr& l) { setDef(l.dst, VRegType::Ptr64); },
            [&](const MovImm& m)    { setDef(m.dst, m.type); },
            [&](const InitVar& v)   { setDef(v.dst, v.type); meta[v.dst].isVar = true; },
            [&](const InitVarF& v)  { setDef(v.dst, v.type); meta[v.dst].isVar = true; },
            [&](const DeclVar& v)   { setDef(v.dst, v.type); meta[v.dst].isVar = true; },
            [&](const Add& a)      { setBinOp(a.dst, a.lhs, a.rhs, a.type); },
            [&](const Sub& s)      { setBinOp(s.dst, s.lhs, s.rhs, s.type); },
            [&](const Mul& m)      { setBinOp(m.dst, m.lhs, m.rhs, m.type); },
            [&](const Div& d)      { setBinOp(d.dst, d.lhs, d.rhs, d.type); },
            [&](const Mod& m)      { setBinOp(m.dst, m.lhs, m.rhs, m.type); },
            [&](const Neg& n)      { setDef(n.dst, n.type); addUse(n.src); },
            [&](const BitAnd& a)   { setBinOp(a.dst, a.lhs, a.rhs, a.type); },
            [&](const BitOr& o)    { setBinOp(o.dst, o.lhs, o.rhs, o.type); },
            [&](const BitXor& x)   { setBinOp(x.dst, x.lhs, x.rhs, x.type); },
            [&](const BitNot& n)   { setDef(n.dst, n.type); addUse(n.src); },
            [&](const Shift& s)    { setBinOp(s.dst, s.lhs, s.rhs, s.type); },
            [&](const ShiftImm& s) { setDef(s.dst, s.type); addUse(s.src); },
            [&](const PackF32x2& p) { setDef(p.dst, VRegType::Float64); addUse(p.lo); addUse(p.hi); },
            [&](const Cmp& c)      { setDef(c.dst, VRegType::Uint8); addUse(c.lhs); addUse(c.rhs); },
            [&](const Convert& c)  { setDef(c.dst, c.to); addUse(c.src); },
            [&](const CallC& c) {
                if (c.callee) addUse(*c.callee);
                addCallArgs(c.args, target.intArgs, c.structArgs);
                for (int k = 0; k < (int)c.dsts.size(); k++)
                    setDef(c.dsts[k], c.retTypes[k]);
            },
            [&](const CallPln& c) {
                addCallArgs(c.args, target.intArgs, {});
                for (int k = 0; k < (int)c.dsts.size(); k++)
                    setDef(c.dsts[k], c.retTypes[k]);
            },
            [&](const CallSys& c) {
                addCallArgs(c.args, target.syscallArgs, {});
                for (int k = 0; k < (int)c.dsts.size(); k++)
                    setDef(c.dsts[k], c.retTypes[k]);
            },
            [&](const RetPln& r) {
                for (VReg vr : r.rets) {
                    addUse(vr);
                    meta[vr].isRetValue = true;
                }
            },
            [&](const CondJmp& cj) { addUse(cj.cond); },
            [&](const Label& lbl)  { label_idx[lbl.name] = i; },
            // Mov copies src into dst (the variable's canonical VReg). The write
            // keeps dst live too: a register freed before a later Mov into dst
            // could be handed to another value the Mov would clobber.
            [&](const Mov& mv)        {
                addUse(mv.src);
                addUse(mv.dst);
                meta[mv.dst].writes.push_back(i);
            },
            [&](const Copy& c)        { setDef(c.dst, c.type); addUse(c.src); },
            [&](const DerefLoadIdx& dl)  { setDef(dl.dst, dl.type); addUse(dl.base); addUse(dl.idx); },
            [&](const DerefStoreIdx& ds) { addUse(ds.base); addUse(ds.idx); addUse(ds.src); },
            [&](const CalcAddrIdx& ca)   { setDef(ca.dst, VRegType::Ptr64); addUse(ca.base); addUse(ca.idx); },
            [&](const DerefLoad&  dl)    { setDef(dl.dst, dl.type); addUse(dl.ptr); },
            [&](const DerefStore& ds)    { addUse(ds.ptr); addUse(ds.src); },
            [&](const CalcAddr&   ca)    { setDef(ca.dst, VRegType::Ptr64); addUse(ca.ptr); },
            // Taking a local's address forces it to a stable stack slot for the
            // rest of its lifetime, exactly like an InitVar-declared variable —
            // reuse the isVar mechanism rather than a second forced-stack path.
            [&](const LeaLocal&   ll)    {
                setDef(ll.dst, VRegType::Ptr64);
                meta[ll.local].isVar = meta[ll.local].addrTaken = true;
                addUse(ll.local);
            },
            [&](const FrameAddr&  fa)    { setDef(fa.dst, VRegType::Ptr64); },
            [&](const BlockEnter&) {},
            [&](const BlockLeave&) {},
            [&](const Jmp&)        {},
        }, instr);
    }

    // Whether an instruction strictly between `from` and `to` overwrites the register:
    // the one at `to` reads its operands before it writes.
    auto clobbered = [&](PhysReg reg, int from, int to) {
        auto it = clobberedAt.find(reg);
        if (it == clobberedAt.end()) return false;
        auto next = upper_bound(it->second.begin(), it->second.end(), from);
        return next != it->second.end() && *next < to;
    };

    // Collect loop regions: backward jumps define [loop_start_label_idx, jmp_idx].
    vector<pair<int,int>> loop_regions;
    for (int i = 0; i < (int)func.instrs.size(); i++) {
        if (auto* j = get_if<Jmp>(&func.instrs[i])) {
            auto it = label_idx.find(j->label);
            if (it != label_idx.end() && it->second < i)
                loop_regions.push_back({it->second, i});
        }
    }

    // A value defined before a loop and used inside it is re-read on the next
    // iteration (even if the loop defines it again), so it must survive until the backward jump, not just its last
    // textual use. Repeat until stable so nested loops extend to the outermost.
    for (auto& [vreg, m] : meta) {
        m.live_end = m.last_any_use;
        for (auto& [ci, pos] : m.call_uses) m.live_end = max(m.live_end, ci);
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& [ls, le] : loop_regions) {
                if (m.first_def < ls && ls <= m.live_end && m.live_end < le) {
                    m.live_end = le;
                    changed = true;
                }
            }
        }
    }

    // Static estimate of how often an instruction runs: x10 per enclosing loop.
    vector<double> weight(func.instrs.size(), 1.0);
    for (auto& [ls, le] : loop_regions)
        for (int i = ls; i <= le; i++) weight[i] *= 10;

    // Step 2: Assign physical registers or stack slots.
    RegMap result;

    int stack_bytes = 0;  // bytes consumed below %rbp so far

    static auto sizeOfType = [](VRegType type) -> int {
        switch (type) {
            case VRegType::Int8:   return 1;
            case VRegType::Int16:  return 2;
            case VRegType::Int32:  return 4;
            case VRegType::Float32: return 4;
            case VRegType::Float80: return 16;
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
            allocTempStackSlot(vreg, type, vm.def_idx);
        } else {
            allocStackSlot(vreg, type);
        }
    };

    // Integer values not bound to a register their instructions name; they are
    // given registers together, once all are known (below).
    vector<VReg> intCands;
    auto allocIntRegOrStack = [&](VReg vreg, VRegType type) {
        // Float VRegs cannot use integer callee-saved registers; always spill to stack.
        if (isFloat(type) || isX87(type)) allocStack(vreg, type);
        else intCands.push_back(vreg);
    };

    // Pre-bind parameters to argument registers, each class in its own
    // sequence (SysV), overflow of either class to the caller's stack in order.
    // A parameter whose argument register is clobbered within its live range
    // moves to a callee-saved register or the stack at entry.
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
            // Stack parameter: passed by caller above %rbp, from 16(%rbp).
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
        }
    }

    // Float VRegs take XMM registers where estimated cheaper than the stack:
    // the stack costs every access; a register costs, for a value living across
    // a call (XMM registers are all caller-saved), a store to its home slot
    // after each write and a reload after each such call. Linear scan; when
    // registers run short, the values saving the most keep them.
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
        struct Cand { VReg vr; int start, end; double gain; vector<int> crossed; int reg = -1; };
        vector<Cand> cands;
        auto paramToStack = [&](VReg vr) {
            allocStackSlot(vr, meta[vr].type);
            pendingParamCopies.push_back({floatParamRegs[vr], vr, meta[vr].type});
        };
        for (auto& [vreg, m] : meta) {
            if (!isFloat(m.type) || result.count(vreg)) continue;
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
        vector<int> owner(target.floatAlloc.size(), -1);  // cands index holding each reg
        for (int k = 0; k < (int)cands.size(); k++) {
            int pick = -1;
            for (int r = 0; r < (int)owner.size(); r++) {
                // Strictly before: an operand dying at this instruction is still read by it.
                if (owner[r] >= 0 && cands[owner[r]].end < cands[k].start) owner[r] = -1;
                if (owner[r] < 0 && pick < 0) pick = r;
            }
            if (pick < 0) {
                for (int r = 0; r < (int)owner.size(); r++)
                    if (pick < 0 || cands[owner[r]].gain < cands[owner[pick]].gain) pick = r;
                if (pick < 0 || cands[owner[pick]].gain >= cands[k].gain) continue;
                cands[owner[pick]].reg = -1;
            }
            owner[pick] = k;
            cands[k].reg = pick;
        }
        for (auto& c : cands) {
            const VRegMeta& m = meta[c.vr];
            auto pit = floatParamRegs.find(c.vr);
            if (c.reg < 0) {
                if (pit != floatParamRegs.end()) paramToStack(c.vr);
                continue;  // a variable goes to Pass B, a temp to the stack below
            }
            PhysLoc loc{target.floatAlloc[c.reg], m.type};
            if (!c.crossed.empty()) {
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
        if (result.count(vreg)) continue;  // already bound (e.g., param pre-binding)
        if (m.isVar) continue;  // Pass B always allocates isVar to stack

        if (m.call_uses.empty()) {
            bool is_flt = isFloat(m.type) || isX87(m.type);
            if (m.isRetValue && numRetValues == 1 && !is_flt) {
                if (!clobbered(target.intRet, m.def_idx, m.live_end)) {
                    result[vreg] = PhysLoc{target.intRet, m.type}; // LCOV_EXCL_BR_LINE
                } else {
                    allocIntRegOrStack(vreg, m.type);
                }
            } else if (m.isRetValue) {
                // Multi-return value: use callee-saved so each survives until RetPln.
                allocIntRegOrStack(vreg, m.type);
            } else if (m.last_any_use >= 0) {
                // Used only as Add operand (not directly by any call)
                allocIntRegOrStack(vreg, m.type);
            }
            // else: dead — no allocation needed
            continue;
        }

        // Has call uses — determine whether callee-saved is needed.
        // The argument register holds the value only up to the call, which
        // clobbers it: a later use (e.g. a struct pointer passed as an
        // out-param, then dereferenced) needs the value kept elsewhere.
        PhysReg desired = m.call_uses.front().second;
        int use_idx = m.call_uses.front().first;
        bool needs_callee_saved = m.call_uses.size() > 1 || m.live_end > use_idx
            || clobbered(desired, m.def_idx, use_idx);

        if (needs_callee_saved) {
            allocIntRegOrStack(vreg, m.type);
        } else {
            // If another vreg mapped to the desired register is still live at this vreg's
            // definition point, we'd clobber it.  Detect this and use callee-saved instead.
            // (e.g. Mod dst and the rhs param both want %rsi, but rhs is still live at Mod.)
            bool conflict = false;
            for (auto& [vr, loc] : result) {
                if (loc.isStack() || loc.reg != desired) continue;
                // Check if vr is live at m.def_idx.
                // Params have def_idx=-1 (never set by an instruction); treat them as
                // defined at 0 (live from function entry).
                const VRegMeta& um = meta[vr];
                int u_def = (um.def_idx < 0) ? 0 : um.def_idx;
                if (u_def > m.def_idx) continue;
                int u_last = um.live_end;
                // Strict ">": if u_last == m.def_idx the existing VReg's last use is the
                // same instruction as m's definition (e.g. call args die when the call
                // produces its result), so no real conflict.
                if (u_last > m.def_idx) { conflict = true; break; }
            }
            if (conflict) {
                allocIntRegOrStack(vreg, m.type);
            } else {
                result[vreg] = PhysLoc{desired, m.type}; // LCOV_EXCL_BR_LINE
            }
        }
    }

    // Linear scan: a value takes a caller-saved register of target.intAlloc that
    // nothing in its live range clobbers, else a callee-saved one. A register
    // frees when its value's live range ends, so values that do not overlap
    // share it. When callee-saved registers run short, the values accessed
    // most (weighted by loop depth) keep them.
    vector<PhysReg> usedCallee;
    {
        struct Cand { VReg vr; int start, end; double gain; int reg = -1; bool callee = false; };
        // Values already bound to an intAlloc register, as the live ranges holding it.
        map<PhysReg, vector<pair<int,int>>> bound;
        for (auto& [vr, loc] : result)
            if (!loc.isStack()) bound[loc.reg].push_back({meta[vr].first_def, meta[vr].live_end});
        vector<Cand> cands;
        for (VReg vr : intCands) {
            const VRegMeta& m = meta[vr];
            double gain = 0;
            for (int a : m.accesses) gain += weight[a];
            cands.push_back({vr, m.first_def, m.live_end, gain});
        }
        stable_sort(cands.begin(), cands.end(),
                    [](const Cand& a, const Cand& b) { return a.start < b.start; });
        // An instruction both reading the value and clobbering the register
        // (a call taking it as an argument) may clobber it before the read.
        // A parameter is moved at entry together with others, so stays out.
        auto callerFits = [&](PhysReg reg, const Cand& c) {
            if (c.start < 0 || clobbered(reg, c.start, c.end + 1)) return false;
            for (auto& [s, e] : bound[reg])
                if (!(e < c.start || c.end < s)) return false;
            return true;
        };
        vector<int> callerOwner(target.intAlloc.size(), -1);
        vector<int> owner(target.calleeSaved.size(), -1);  // cands index holding each reg
        vector<bool> used(target.calleeSaved.size(), false);
        for (int k = 0; k < (int)cands.size(); k++) {
            int pick = -1;
            for (int r = 0; r < (int)callerOwner.size(); r++) {
                if (callerOwner[r] >= 0 && cands[callerOwner[r]].end < cands[k].start) callerOwner[r] = -1;
                if (callerOwner[r] < 0 && pick < 0 && callerFits(target.intAlloc[r], cands[k])) pick = r;
            }
            if (pick >= 0) {
                callerOwner[pick] = k;
                cands[k].reg = pick;
                continue;
            }
            for (int r = 0; r < (int)owner.size(); r++) {
                // Strictly before: an operand dying at this instruction is still read by it.
                if (owner[r] >= 0 && cands[owner[r]].end < cands[k].start) owner[r] = -1;
                if (owner[r] < 0 && pick < 0) pick = r;
            }
            if (pick < 0) {
                for (int r = 0; r < (int)owner.size(); r++)
                    if (pick < 0 || cands[owner[r]].gain < cands[owner[pick]].gain) pick = r;
                if (pick < 0 || cands[owner[pick]].gain >= cands[k].gain) continue;
                cands[owner[pick]].reg = -1;
            }
            owner[pick] = k;
            cands[k].reg = pick;
            cands[k].callee = true;
        }
        for (auto& c : cands) {
            VRegType type = meta[c.vr].type;
            if (c.reg < 0) {
                allocStack(c.vr, type);
            } else if (!c.callee) {
                result[c.vr] = PhysLoc{target.intAlloc[c.reg], type}; // LCOV_EXCL_BR_LINE
            } else {
                result[c.vr] = PhysLoc{target.calleeSaved[c.reg], type}; // LCOV_EXCL_BR_LINE
                used[c.reg] = true;
            }
        }
        for (int r = 0; r < (int)used.size(); r++)
            if (used[r]) usedCallee.push_back(target.calleeSaved[r]);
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
        for (auto& [vreg, m] : meta)
            if (m.isVar && m.def_idx >= 0)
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

        for (int i = 0; i < (int)func.instrs.size(); i++) {
            auto it = varsByDefIdx.find(i);
            if (it != varsByDefIdx.end())
                for (VReg vr : it->second)
                    allocInitVar(vr, meta[vr].type);
            if (auto* bl = std::get_if<BlockLeave>(&func.instrs[i])) {
                for (VReg vr : bl->expiredVars) {
                    if (result.count(vr) && result[vr].isStack())
                        freePool[sizeOfType(result[vr].type)].push_back(result[vr].stackOffset);
                }
            }
        }
    }

    // Reserve stack slots at the top of the frame to save any callee-saved
    // registers that were allocated.  Shift existing stack slot offsets down to
    // make room, then include the save area in stack_bytes.
    int k = usedCallee.size();
    if (k > 0) {
        int save_area = k * 8;
        for (auto& [vreg, loc] : result) {
            if (loc.isStack() && loc.stackOffset < 0)
                loc.stackOffset -= save_area;
            if (loc.homeOffset < 0)
                loc.homeOffset -= save_area;
        }
        stack_bytes += save_area;
    }

    // Frame blocks go below everything already placed, so the callee-saved
    // shift above cannot break their alignment; %rbp itself is 16-byte aligned.
    vector<int> frameBlockOffsets;
    for (auto& b : func.frameBlocks) {
        assert(b.align > 0 && b.align <= 16 && 16 % b.align == 0);
        int s = stack_bytes + b.size;
        while (s % b.align != 0) s++;
        frameBlockOffsets.push_back(-s);
        stack_bytes = s;
    }

    // Align frame size for ABI compliance: call pushes the 8-byte return
    // address, then pushq %rbp restores 16-byte alignment, so frameSize must
    // be a multiple of 16.
    int frameSize = alignUp(stack_bytes, 16);

    vector<RegAllocResult::ParamCopy> paramCopies;
    for (auto& [argReg, vreg, ptype] : pendingParamCopies)
        paramCopies.push_back({argReg, result[vreg], ptype});
    for (auto& [argReg, vreg, ptype] : homeParamCopies)
        paramCopies.push_back({argReg, PhysLoc{NoReg, ptype, result[vreg].homeOffset}, ptype});

    return {result, frameSize, usedCallee, paramCopies, frameBlockOffsets, storesAfter, reloadsAfter};
} // LCOV_EXCL_BR_LINE
