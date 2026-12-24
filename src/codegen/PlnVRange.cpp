/// What integer values lie in, and the divisions that knowing it makes unsigned.
///
/// @file PlnVRange.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransformInternal.h"
#include <map>
#include <set>

using namespace std;

namespace {

VRange fullRange(VRegType t)
{
    int bits = intWidth(t) * 8;
    if (isSignedInt(t)) return {-((__int128)1 << (bits - 1)), ((__int128)1 << (bits - 1)) - 1};
    return {0, ((__int128)1 << bits) - 1};
}

bool within(const VRange& r, VRegType t)
{
    VRange f = fullRange(t);
    return f.lo <= r.lo && r.hi <= f.hi;
}

VRegType unsignedOf(VRegType t)
{
    switch (t) {
        case VRegType::Int8:  return VRegType::Uint8;
        case VRegType::Int16: return VRegType::Uint16;
        case VRegType::Int32: return VRegType::Uint32;
        default:              return VRegType::Uint64;
    }
}

class Ranges {
    vector<const VInstr*> code;
    vector<int> blockOf, blockStart;
    vector<vector<int>> succs;
    map<VReg, vector<int>> defsOf;
    set<VReg> params;
    // A VReg defined more than once -> for each block, which of its
    // definitions reach the block's start; found when it is first read.
    map<VReg, vector<vector<char>>> reaching;
    map<int, VRange> memo;
    set<int> busy;

    VRange immRange(long long v, VRegType t)
    {
        if (isSignedInt(t)) return {v, v};
        __int128 u = (unsigned long long)v & (unsigned long long)fullRange(t).hi;
        return {u, u};
    }

public:
    explicit Ranges(const VFunc& func)
    {
        for (auto& [v, t] : func.params) params.insert(v);
        for (int b = 0; b < (int)func.blocks.size(); b++) {
            blockStart.push_back(code.size());
            for (auto& instr : func.blocks[b].instrs) {
                for (auto& [v, t] : operandsOf(instr).writes) defsOf[v].push_back(code.size());
                code.push_back(&instr);
                blockOf.push_back(b);
            }
        }
        blockStart.push_back(code.size());
        for (auto& b : func.blocks) succs.push_back(b.succs);
    }

    const vector<vector<char>>& reachingOf(VReg v)
    {
        auto found = reaching.find(v);
        if (found != reaching.end()) return found->second;
        const vector<int>& ds = defsOf.at(v);
        int nb = succs.size(), nd = ds.size();
        // The last definition in each block, which leaves it.
        vector<int> last(nb, -1);
        for (int k = 0; k < nd; k++) last[blockOf[ds[k]]] = k;
        vector<vector<char>> in(nb, vector<char>(nd, 0)), out(nb, vector<char>(nd, 0));
        for (int b = 0; b < nb; b++)
            if (last[b] >= 0) out[b][last[b]] = 1;
        for (bool changed = true; changed; ) {
            changed = false;
            for (int b = 0; b < nb; b++) {
                for (int k = 0; k < nd; k++)
                    if (last[b] < 0 && in[b][k] && !out[b][k]) { out[b][k] = 1; changed = true; }
                for (int s : succs[b])
                    for (int k = 0; k < nd; k++)
                        if (out[b][k] && !in[s][k]) { in[s][k] = 1; changed = true; }
            }
        }
        return reaching[v] = move(in);
    }

    // What v, of type t, lies in where instruction p reads it.
    VRange at(VReg v, int p, VRegType t)
    {
        auto it = defsOf.find(v);
        if (it == defsOf.end() || params.count(v)) return fullRange(t);
        if (it->second.size() == 1) return defined(it->second[0], t);
        int b = blockOf[p];
        for (int i = p - 1; i >= blockStart[b]; i--)
            for (auto& [w, wt] : operandsOf(*code[i]).writes)
                if (w == v) return defined(i, t);
        const vector<char>& in = reachingOf(v)[b];
        optional<VRange> r;
        for (int k = 0; k < (int)it->second.size(); k++)
            if (in[k]) {
                VRange x = defined(it->second[k], t);
                r = r ? VRange{min(r->lo, x.lo), max(r->hi, x.hi)} : x;
            }
        return r ? *r : fullRange(t);
    }

    // What instruction d gives the VReg it defines, of type t.
    VRange defined(int d, VRegType t)
    {
        if (auto m = memo.find(d); m != memo.end()) return m->second;
        if (!busy.insert(d).second) return fullRange(t);  // through a loop, not followed
        VRange full = fullRange(t);
        VRange r = visit([&](auto& i) -> VRange {
            using T = decay_t<decltype(i)>;
            auto checked = [&](VRange x) { return within(x, t) ? x : full; };
            if constexpr (is_same_v<T, MovImm>) return immRange(i.value, i.type);
            else if constexpr (is_same_v<T, InitVar>) return immRange(i.imm, i.type);
            else if constexpr (is_same_v<T, Mov>) return i.range ? checked(*i.range) : checked(at(i.src, d, i.type));
            else if constexpr (is_same_v<T, Copy>) return checked(at(i.src, d, i.type));
            else if constexpr (is_same_v<T, Convert>) {
                if (!isIntType(i.from) || !isIntType(i.to)) return full;
                return checked(at(i.src, d, i.from));
            }
            else if constexpr (is_same_v<T, BitAnd>) {
                VRange a = at(i.lhs, d, i.type), b = at(i.rhs, d, i.type);
                if (a.lo >= 0 && b.lo >= 0) return {0, min(a.hi, b.hi)};
                if (a.lo >= 0) return {0, a.hi};
                if (b.lo >= 0) return {0, b.hi};
                return full;
            }
            else if constexpr (is_same_v<T, Add>) {
                VRange a = at(i.lhs, d, i.type), b = at(i.rhs, d, i.type);
                return checked({a.lo + b.lo, a.hi + b.hi});
            }
            else if constexpr (is_same_v<T, Sub>) {
                VRange a = at(i.lhs, d, i.type), b = at(i.rhs, d, i.type);
                return checked({a.lo - b.hi, a.hi - b.lo});
            }
            else return full;
        }, *code[d]);
        busy.erase(d);
        memo[d] = r;
        return r;
    }
};

} // namespace

void useUnsignedDivs(VFunc& func)
{
    auto signedDiv = [](const VInstr& instr) {
        if (auto* d = get_if<Div>(&instr)) return isSignedInt(d->type);
        if (auto* m = get_if<Mod>(&instr)) return isSignedInt(m->type);
        return false;
    };
    bool any = false;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) any = any || signedDiv(instr);
    if (!any) return;

    func.linkBlocks();
    Ranges ranges(func);
    int p = 0;
    vector<pair<VInstr*, int>> divs;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            if (signedDiv(instr)) divs.push_back({&instr, p});
            p++;
        }
    for (auto [instr, at] : divs)
        visit([&](auto& i) {
            using T = decay_t<decltype(i)>;
            if constexpr (is_same_v<T, Div> || is_same_v<T, Mod>)
                if (ranges.at(i.lhs, at, i.type).lo >= 0 && ranges.at(i.rhs, at, i.type).lo >= 0)
                    i.type = unsignedOf(i.type);
        }, *instr);
}
