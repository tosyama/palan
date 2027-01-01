/// Transforms of loops over packs.
///
/// @file PlnVPack.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVTransformInternal.h"
#include <algorithm>
#include <map>
#include <set>

using namespace std;

namespace {

// The blocks first to last: the body, then the test jumping back to it.
struct PackLoop {
    size_t first, last;
};

// Where a pack is in memory, as an instruction loading or storing it has it.
struct PackAt { VReg idx, len; int size; };

optional<PackAt> packAt(const VInstr& instr)
{
    if (auto* l = get_if<PackLoad>(&instr)) return {{l->idx, l->len, l->size}};
    if (auto* s = get_if<PackStore>(&instr)) return {{s->idx, s->len, s->size}};
    return nullopt;
}

// The loop as a `pack for` is lowered, entered at its test `index < length` by
// the block before it alone, or none.
optional<PackLoop> loopOf(const VFunc& func, size_t at, VReg idx)
{
    const auto& blocks = func.blocks;
    optional<PackLoop> loop;
    for (size_t b = at; b < blocks.size(); b++)
        for (int s : blocks[b].succs)
            if ((size_t)s <= at && (!loop || b - s < loop->last - loop->first)) loop = {(size_t)s, b};
    if (!loop || loop->first == 0) return nullopt;

    const auto& test = blocks[loop->last].instrs;
    if (test.size() != 2) return nullopt;
    auto* c = get_if<Cmp>(&test[0]);
    auto* j = get_if<CondJmp>(&test[1]);
    if (!c || !j || c->op != "<" || c->lhs != idx || j->cond != c->dst || j->jumpIfZero) return nullopt;

    size_t pre = loop->first - 1;
    if (blocks[pre].instrs.empty() || !holds_alternative<Jmp>(blocks[pre].instrs.back())) return nullopt;
    for (size_t b = 0; b < blocks.size(); b++) {
        if (b >= loop->first && b <= loop->last) continue;
        for (int s : blocks[b].succs)
            if ((size_t)s >= loop->first && (size_t)s <= loop->last && (b != pre || (size_t)s != loop->last)) return nullopt;
    }
    return loop;
}

// Every VReg an instruction names, those going out of scope included.
vector<VReg> named(const VInstr& instr)
{
    VOperands ops = operandsOf(instr);
    vector<VReg> all = ops.reads;
    for (auto& [v, t] : ops.writes) all.push_back(v);
    if (auto* l = get_if<BlockLeave>(&instr)) all.insert(all.end(), l->expiredVars.begin(), l->expiredVars.end());
    return all;
}

} // namespace

void splitPackLoops(VFunc& func)
{
    // A larger body takes so long that the count saved does not show.
    const size_t maxBody = 40;
    func.linkBlocks();
    for (size_t at = 0; at < func.blocks.size(); at++) {
        auto& in = func.blocks[at].instrs;
        auto found = find_if(in.begin(), in.end(), [](auto& i) { return packAt(i).has_value(); });
        if (found == in.end()) continue;
        const PackAt pack = *packAt(*found);
        if (pack.len < 0) continue;
        optional<PackLoop> loop = loopOf(func, at, pack.idx);
        if (!loop) continue;
        auto& blocks = func.blocks;
        VReg count = pack.len;
        const long long packLen = 16 / pack.size;

        size_t size = 0;
        bool plainCount = true;
        set<VReg> outside, inside;
        for (auto& [v, t] : func.params) outside.insert(v);
        for (size_t b = 0; b < blocks.size(); b++)
            for (auto& instr : blocks[b].instrs) {
                bool in = b >= loop->first && b <= loop->last;
                for (VReg v : named(instr)) (in ? inside : outside).insert(v);
                if (!in) continue;
                if (!holds_alternative<BlockEnter>(instr) && !holds_alternative<BlockLeave>(instr)) size++;
                for (auto& [v, t] : operandsOf(instr).writes)
                    if (v == count) plainCount &= holds_alternative<Sub>(instr) || holds_alternative<Mov>(instr);
            }
        if (size > maxBody || !plainCount || outside.count(count)) continue;

        VReg next = nextVReg(func);
        map<VReg, VReg> to;
        for (VReg v : inside)
            if (!outside.count(v)) to[v] = next++;
        auto reg = [&](VReg v) { auto it = to.find(v); return it == to.end() ? v : it->second; };
        set<string> labels;
        for (size_t b = loop->first; b <= loop->last; b++) labels.insert(blocks[b].label);
        auto label = [&](const string& l) { return labels.count(l) ? l + "_whole" : l; };

        const string test = blocks[loop->last].label;
        VReg whole = to.at(count), lastStart = next++;
        VReg length = get<Cmp>(blocks[loop->last].instrs[0]).rhs;
        vector<VBlock> copy;
        // The last index a whole pack starts at.
        copy.push_back({test + "_split", {MovImm{whole, VRegType::Int64, packLen},
                                          Sub{lastStart, length, whole, VRegType::Int64}, Jmp{label(test)}}, {}});
        for (size_t b = loop->first; b <= loop->last; b++) {
            VBlock blk{blocks[b].label.empty() ? "" : label(blocks[b].label), {}, {}};
            for (VInstr instr : blocks[b].instrs) {
                VOperands ops = operandsOf(instr);
                if (any_of(ops.writes.begin(), ops.writes.end(), [&](auto& w) { return w.first == count; })) continue;
                renameInstr(instr, reg, label);
                if (auto* k = get_if<PackKeep>(&instr); k && k->len == whole) instr = Copy{k->dst, k->lhs, VRegType::Vec128};
                visit([&](auto& i) { if constexpr (requires { i.len; }) if (i.len == whole) i.len = -1; }, instr);
                blk.instrs.push_back(move(instr));
            }
            copy.push_back(move(blk));
        }
        Cmp& c = get<Cmp>(copy.back().instrs[0]);
        c.op = "<=";
        c.rhs = lastStart;
        copy.push_back({"", {Jmp{test}}, {}});

        get<Jmp>(blocks[loop->first - 1].instrs.back()).label = test + "_split";
        size_t added = copy.size();
        blocks.insert(blocks.begin() + loop->first, make_move_iterator(copy.begin()), make_move_iterator(copy.end()));
        func.linkBlocks();
        at = loop->last + added;
    }
} // LCOV_EXCL_BR_LINE

void fuseMaskNots(VFunc& func)
{
    map<VReg, int> defs = defCounts(func), reads;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            for (VReg v : operandsOf(instr).reads) reads[v]++;
    for (auto& b : func.blocks) {
        auto& in = b.instrs;
        for (size_t k = 0; k < in.size(); k++) {
            auto* a = get_if<BitAnd>(&in[k]);
            if (!a || a->type != VRegType::Vec128) continue;
            for (auto [opposite, other] : {pair{a->lhs, a->rhs}, {a->rhs, a->lhs}}) {
                if (defs[opposite] != 1 || reads[opposite] != 1) continue;
                size_t n = k;
                while (n > 0 && !(get_if<BitNot>(&in[n - 1]) && get<BitNot>(in[n - 1]).dst == opposite)) n--;
                if (n == 0) continue;
                VReg mask = get<BitNot>(in[n - 1]).src;
                if (defs[mask] != 1) continue;
                in[k] = PackAndNot{a->dst, mask, other};
                in.erase(in.begin() + (n - 1));
                k--;
                break;
            }
        }
    }
}

void deferMaskSearch(VFunc& func)
{
    map<VReg, int> defs = defCounts(func), reads;
    map<VReg, long long> consts;
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs) {
            for (VReg v : operandsOf(instr).reads) reads[v]++;
            if (auto* m = get_if<MovImm>(&instr); m && defs[m->dst] == 1) consts[m->dst] = m->value;
        }
    for (size_t b = 0; b + 1 < func.blocks.size(); b++) {
        auto& in = func.blocks[b].instrs;
        VBlock& found = func.blocks[b + 1];
        if (in.empty() || !found.label.empty()) continue;
        auto* j = get_if<CmpJmp>(&in.back());
        if (!j || j->op != "<" || !j->jumpIfFalse || !consts.count(j->rhs)) continue;
        auto at = find_if(in.begin(), in.end(), [&](auto& i) {
            auto* f = get_if<FindFirst>(&i);
            return f && f->len < 0 && f->dst == j->lhs && consts[j->rhs] == 16 / f->size;
        });
        if (at == in.end() || defs[j->lhs] != 1) continue;
        int readThere = 0;
        for (auto& instr : found.instrs)
            for (VReg v : operandsOf(instr).reads) readThere += v == j->lhs;
        if (reads[j->lhs] != readThere + 1) continue;
        FindFirst search = get<FindFirst>(*at);
        // The mask is a value of the expression alone, defined once.
        if (defs[search.src] != 1) continue;
        in.back() = MaskJmp{j->label, search.src};
        in.erase(at);
        found.instrs.insert(found.instrs.begin(), search);
    }
}
