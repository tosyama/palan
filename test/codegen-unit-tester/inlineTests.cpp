/// Inlining tests.
///
/// @file inlineTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include <algorithm>
#include <set>
#include "PlnVInline.h"

static const VRegType I64 = VRegType::Int64;

static vector<VInstr> code(const VFunc& f)
{
    vector<VInstr> all;
    for (auto& b : f.blocks) all.insert(all.end(), b.instrs.begin(), b.instrs.end());
    return all;
}

template <class T>
static int count(const VFunc& f)
{
    int n = 0;
    for (auto& i : code(f)) n += std::holds_alternative<T>(i);
    return n;
}

static const VFunc* find(const VProg& p, const string& name)
{
    for (auto& f : p.funcs)
        if (f.name == name) return &f;
    return nullptr;
}

// double(x) = x + x, with `extra` more additions.
static VFunc adder(const string& name, VReg base, bool isExport, int extra = 0)
{
    VFunc f;
    f.name = name;
    f.isExport = isExport;
    f.params = {{base, I64}};
    f.emit(Add{base + 1, base, base, I64});
    for (int k = 0; k < extra; k++) f.emit(Add{base + 1, base + 1, base, I64});
    f.emit(RetPln{{base + 1}, {I64}});
    f.linkBlocks();
    return f;
}

// Returns callee(a) for each callee, summed.
static VFunc caller(const string& name, const vector<string>& callees)
{
    VFunc f;
    f.name = name;
    f.isExport = true;
    f.params = {{100, I64}};
    VReg sum = 101;
    f.emit(MovImm{sum, I64, 0});
    VReg v = 110;
    for (auto& c : callees) {
        f.emit(CallPln{c, {100}, {v}, {I64}});
        f.emit(Add{v + 1, sum, v, I64});
        sum = v + 1;
        v += 2;
    }
    f.emit(RetPln{{sum}, {I64}});
    f.linkBlocks();
    return f;
}

TEST(inline_, small_callee_expanded) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true));
    p.funcs.push_back(caller("f", {"g", "g"}));
    inlineCalls(p);

    const VFunc* f = find(p, "f");
    ASSERT_NE(f, nullptr);
    EXPECT_NE(find(p, "g"), nullptr);
    EXPECT_EQ(count<CallPln>(*f), 0);
    // The parameter is bound to the argument, the result copied to the call's
    // destination; each copy has registers of its own.
    vector<VInstr> c = code(*f);
    vector<VReg> params, sums;
    for (auto& i : c) {
        if (auto* x = std::get_if<Copy>(&i); x && x->src == 100) params.push_back(x->dst);
        if (auto* x = std::get_if<Add>(&i); x && x->lhs == x->rhs) {
            sums.push_back(x->dst);
            EXPECT_EQ(std::count(params.begin(), params.end(), x->lhs), 1);
        }
    }
    ASSERT_EQ(params.size(), 2u);
    EXPECT_NE(params[0], params[1]);
    EXPECT_GT(params[0], 111);
    ASSERT_EQ(sums.size(), 2u);
    EXPECT_NE(sums[0], sums[1]);
    for (auto& i : c)
        if (auto* x = std::get_if<Copy>(&i); x && (x->dst == 110 || x->dst == 112))
            EXPECT_TRUE(x->src == sums[0] || x->src == sums[1]);
}

// A body without branches goes on from the call, and what followed the call
// from its return, so a block holds them all.
TEST(inline_, straight_callee_joined) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true));
    p.funcs.push_back(caller("f", {"g", "g"}));
    inlineCalls(p);
    EXPECT_EQ(find(p, "f")->blocks.size(), 1u);
}

// Values passed through a frame block, and the copies left of them, do not
// count: only the addition and the return do.
TEST(inline_, size_after_transforms) {
    const VRegType F32 = VRegType::Float32;
    VFunc f;
    f.name = "g";
    f.params = {{0, F32}, {1, F32}};
    f.frameBlocks = {{8, 4}};
    f.emit(Copy{2, 0, F32});
    f.emit(FrameAddr{3, 0});
    f.emit(DerefStore{3, 0, 2, F32});
    f.emit(DerefStore{3, 4, 1, F32});
    f.emit(DerefLoad{4, 3, 0, F32});
    f.emit(DerefLoad{5, 3, 4, F32});
    f.emit(Add{6, 4, 5, F32});
    f.emit(RetPln{{6}, {F32}});
    f.linkBlocks();
    EXPECT_EQ(inlineSize(f), 2);
    EXPECT_EQ(f.blocks[0].instrs.size(), 8u);
}

TEST(inline_, large_callee_kept) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true, InlineMaxSize));
    p.funcs.push_back(caller("f", {"g", "g"}));
    inlineCalls(p);
    EXPECT_EQ(count<CallPln>(*find(p, "f")), 2);
}

// Another module may call it too, so it stays beside its copy.
TEST(inline_, exported_called_once) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true, InlineMaxSize));
    p.funcs.push_back(caller("f", {"g"}));
    inlineCalls(p);
    EXPECT_NE(find(p, "g"), nullptr);
    EXPECT_EQ(count<CallPln>(*find(p, "f")), 0);
}

// A function no other module or pointer reaches, called once, is expanded
// whatever its size and not emitted.
TEST(inline_, called_once_absorbed) {
    VProg p;
    p.funcs.push_back(adder("g", 0, false, InlineMaxSize));
    p.funcs.push_back(caller("f", {"g"}));
    inlineCalls(p);
    EXPECT_EQ(find(p, "g"), nullptr);
    EXPECT_EQ(count<CallPln>(*find(p, "f")), 0);
}

TEST(inline_, address_taken_emitted) {
    VProg p;
    p.funcs.push_back(adder("g", 0, false, InlineMaxSize));
    p.funcs.push_back(caller("f", {"g"}));
    p.funcs[1].blocks[0].instrs.insert(p.funcs[1].blocks[0].instrs.begin(), LeaLabel{120, VRegType::Ptr64, "g"});
    inlineCalls(p);
    EXPECT_NE(find(p, "g"), nullptr);
    EXPECT_EQ(count<CallPln>(*find(p, "f")), 0);
}

TEST(inline_, recursion_kept) {
    VProg p;
    p.funcs.push_back(caller("self", {"self"}));
    p.funcs.push_back(caller("a", {"b"}));
    p.funcs.push_back(caller("b", {"a"}));
    for (auto& f : p.funcs) f.isExport = false;
    inlineCalls(p);
    ASSERT_EQ(p.funcs.size(), 3u);
    for (auto& f : p.funcs) EXPECT_EQ(count<CallPln>(f), 1);
}

// What a callee calls is expanded into it first, and the callee is measured after.
TEST(inline_, bottom_up) {
    VProg p;
    p.funcs.push_back(caller("f", {"g", "g"}));
    VFunc g = caller("g", {"h"});
    p.funcs.push_back(g);
    p.funcs.push_back(adder("h", 0, true, InlineMaxSize - 3));
    inlineCalls(p);
    EXPECT_EQ(count<CallPln>(*find(p, "g")), 0);
    EXPECT_EQ(count<CallPln>(*find(p, "f")), 2);
}

TEST(inline_, top_level_keeps_small_calls) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true));
    p.funcs.push_back(adder("once", 10, false));
    p.funcs.push_back(caller("m..main", {"g", "once"}));
    inlineCalls(p);
    vector<VInstr> c = code(*find(p, "m..main"));
    ASSERT_EQ(count<CallPln>(*find(p, "m..main")), 1);
    for (auto& i : c)
        if (auto* x = std::get_if<CallPln>(&i)) EXPECT_EQ(x->name, "g");
    EXPECT_EQ(find(p, "once"), nullptr);
}

// Each return assigns the call's destination and leaves the copy; the
// callee's labels and frame blocks are its own in the caller.
TEST(inline_, returns_labels_frames) {
    VFunc g;
    g.name = "g";
    g.isExport = true;
    g.params = {{0, I64}};
    g.frameBlocks = {{8, 8}};
    g.emit(FrameAddr{1, 0});
    g.emit(DerefStore{1, 0, 0, I64});
    g.emit(CondJmp{".L1_else", 0, true});
    g.emit(MovImm{2, I64, 1});
    g.emit(RetPln{{2}, {I64}});
    g.label(".L1_else");
    g.emit(MovImm{3, I64, 2});
    g.emit(RetPln{{3}, {I64}});
    g.linkBlocks();

    VProg p;
    p.funcs.push_back(g);
    VFunc f = caller("f", {"g", "g"});
    f.frameBlocks = {{4, 4}};
    p.funcs.push_back(f);
    inlineCalls(p);

    const VFunc& r = *find(p, "f");
    EXPECT_EQ(r.frameBlocks.size(), 3u);
    EXPECT_EQ(count<DeclVar>(r), 2);
    EXPECT_EQ(count<Mov>(r), 4);
    vector<int> blocksUsed;
    std::set<string> labels;
    for (auto& b : r.blocks) {
        if (!b.label.empty()) EXPECT_TRUE(labels.insert(b.label).second);
        for (auto& i : b.instrs)
            if (auto* fa = std::get_if<FrameAddr>(&i)) blocksUsed.push_back(fa->block);
    }
    EXPECT_EQ(blocksUsed, (vector<int>{1, 2}));
    for (auto& b : r.blocks)
        for (auto& i : b.instrs) {
            if (auto* j = std::get_if<Jmp>(&i)) EXPECT_TRUE(labels.count(j->label));
            if (auto* j = std::get_if<CondJmp>(&i)) EXPECT_TRUE(labels.count(j->label));
        }
    // The second return falls into what follows the call.
    EXPECT_EQ(count<Jmp>(r), 2);
}

// What only the top level calls, once, runs once too.
TEST(inline_, called_once_from_top_level) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true));
    VFunc t = caller("t", {"g", "g"});
    t.isExport = false;
    p.funcs.push_back(t);
    p.funcs.push_back(caller("m..main", {"t"}));
    inlineCalls(p);
    EXPECT_EQ(find(p, "t"), nullptr);
    EXPECT_EQ(count<CallPln>(*find(p, "m..main")), 2);
}

// What runs once expands a small function in a loop: there it runs many times.
TEST(inline_, top_level_loop_expands_small_calls) {
    VProg p;
    p.funcs.push_back(adder("g", 0, true));
    VFunc m;
    m.name = "m..main";
    m.emit(MovImm{100, I64, 0});
    m.emit(CallPln{"g", {100}, {101}, {I64}});
    m.emit(Jmp{"start"});
    m.label("body");
    m.emit(CallPln{"g", {100}, {102}, {I64}});
    m.label("start");
    m.emit(CondJmp{"body", 101, false});
    m.emit(RetPln{{}, {}});
    m.linkBlocks();
    p.funcs.push_back(m);
    inlineCalls(p);
    const VFunc* main = find(p, "m..main");
    ASSERT_EQ(count<CallPln>(*main), 1);
    EXPECT_EQ(std::get<CallPln>(main->blocks[0].instrs[1]).dsts[0], 101);
}

// Another module's function is expanded with its literals copied under labels
// of their own, unless it names a function or static variable that module
// does not export.
TEST(inline_, other_module) {
    VProg m;
    m.floatData.push_back({".LF0", "0.5", VRegType::Float64});
    m.bss.push_back({"m.hidden", 8, 8, false});
    VFunc lit;
    lit.name = "m..lit";
    lit.isExport = true;
    lit.emit(InitVarF{0, VRegType::Float64, ".LF0"});
    lit.emit(RetPln{{0}, {VRegType::Float64}});
    m.funcs.push_back(lit);
    VFunc hid;
    hid.name = "m..hid";
    hid.isExport = true;
    hid.emit(LeaLabel{0, VRegType::Ptr64, "m.hidden"});
    hid.emit(DerefLoad{1, 0, 0, I64});
    hid.emit(RetPln{{1}, {I64}});
    m.funcs.push_back(hid);

    VProg p;
    p.floatData.push_back({".LF0", "1.0", VRegType::Float64});
    VFunc f;
    f.name = "f";
    f.isExport = true;
    f.emit(CallPln{"m..lit", {}, {10}, {VRegType::Float64}});
    f.emit(CallPln{"m..lit", {}, {11}, {VRegType::Float64}});
    f.emit(CallPln{"m..hid", {}, {12}, {I64}});
    f.emit(CallPln{"other..g", {}, {13}, {I64}});
    f.emit(RetPln{{12}, {I64}});
    p.funcs.push_back(f);

    int asked = 0;
    inlineCalls(p, [&](const string& id) -> const VProg* { asked++; return id == "m" ? &m : nullptr; });
    EXPECT_EQ(asked, 2);
    vector<string> calls, floats;
    for (auto& i : code(p.funcs[0])) {
        if (auto* c = std::get_if<CallPln>(&i)) calls.push_back(c->name);
        if (auto* x = std::get_if<InitVarF>(&i)) floats.push_back(x->label);
    }
    EXPECT_EQ(calls, (vector<string>{"m..hid", "other..g"}));
    ASSERT_EQ(floats.size(), 2u);
    EXPECT_EQ(floats[0], floats[1]);
    ASSERT_EQ(p.floatData.size(), 2u);
    EXPECT_EQ(p.floatData[1].label, floats[0]);
    EXPECT_NE(floats[0], ".LF0");
    EXPECT_EQ(p.floatData[1].value, "0.5");
}

// A top level is called only by the program's entry, so is no candidate.
TEST(inline_, candidates) {
    VProg p;
    p.funcs.push_back(adder("m..small", 0, true));
    p.funcs.push_back(adder("m..hidden", 10, false));
    p.funcs.push_back(adder("m..big", 20, true, InlineMaxSize));
    p.funcs.push_back(caller("m..main", {}));
    p.funcs.push_back(caller("m..self", {"m..self"}));
    VFunc uses = caller("m..uses", {"m..hidden", "m..hidden"});
    p.funcs.push_back(uses);
    EXPECT_EQ(inlineCandidates(p), (std::set<string>{"m..small"}));
}
