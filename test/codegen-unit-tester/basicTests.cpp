/// codegen unit tests
///
/// @file basicTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include "PlnRegAlloc.h"
#include "PlnVTransform.h"
#include "PlnX86Internal.h"
#include <algorithm>

static RegAllocResult allocate(VFunc& f, const PlnTarget& target)
{
    f.linkBlocks();
    return allocateRegisters(f, target);
}

// The function's instructions in block order, the allocator's moves included.
static vector<VInstr> code(const VFunc& f)
{
    vector<VInstr> all;
    for (auto& b : f.blocks) all.insert(all.end(), b.instrs.begin(), b.instrs.end());
    return all;
}

// A value the allocator keeps in a register or a slot: no sign-extended
// 32-bit immediate holds it, so its readers cannot take it in place.
static const long long kWide = 1LL << 40;

// Minimal target used across tests: 2 int-arg regs, 1 callee-saved reg.
static const PlnTarget testPhys = {
    { X86Reg::RDI, X86Reg::RSI },  // intArgs
    {},                            // floatArgs
    { X86Reg::RBX },               // calleeSaved
    {}, {}, {}, x86RetRegs, x86Clobbers
};

TEST(regalloc, callpln_retpln) {
    static const PlnTarget testPhysRegs = {
        {X86Reg::RDI, X86Reg::RSI, X86Reg::RDX, X86Reg::RCX, X86Reg::R8, X86Reg::R9},  // intArgs
        {},                                                                            // floatArgs
        {X86Reg::RBX, X86Reg::R12, X86Reg::R13, X86Reg::R14, X86Reg::R15},             // calleeSaved
        {}, {}, {}, x86RetRegs, x86Clobbers
    };

    // Simulate: caller calls add(v0=1, v1=2) -> v2, then returns v2
    VFunc f;
    f.name    = "caller";
    f.emit(MovImm{0, VRegType::Int32, 1});
    f.emit(MovImm{1, VRegType::Int32, 2});
    f.emit(CallPln{"add", {0, 1}, {2}, {VRegType::Int32}});
    f.emit(RetPln{{2}, {VRegType::Int32}});

    RegAllocResult ra = allocate(f, testPhysRegs);
    const RegMap& rm  = ra.regMap;

    // The constants are passed as immediates.
    ASSERT_TRUE(rm.count(0));
    EXPECT_TRUE(rm.at(0).isImm);
    EXPECT_EQ(rm.at(0).imm, 1);
    ASSERT_TRUE(rm.count(1));
    EXPECT_TRUE(rm.at(1).isImm);
    EXPECT_EQ(rm.at(1).imm, 2);

    // v2 is defined by CallPln and used by RetPln — must be allocated
    ASSERT_TRUE(rm.count(2));

    // frame size for non-entry must be a multiple of 16
    EXPECT_EQ(ra.frameSize % 16, 0);
}

// -------- Stack slot sizing --------

// int64 variable → 8-byte slot at -8(%rbp), frameSize 16
TEST(regalloc, stack_int64) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int64, 0});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -8);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Int64);
    EXPECT_EQ(r.frameSize, 16);
}

// int32 variable → 4-byte slot at -4(%rbp), frameSize 16
TEST(regalloc, stack_int32) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int32, 0});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -4);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Int32);
    EXPECT_EQ(r.frameSize, 16);
}

// int32 then int64 → int64 aligned to 8-byte boundary; padding between them
TEST(regalloc, stack_mixed_alignment) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int32, 0});  // offset -4
    func.emit(InitVar{1, VRegType::Int64, 0});  // alignUp(4,8)=8, offset -16

    auto r = allocate(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).stackOffset, -4);
    EXPECT_EQ(r.regMap.at(1).stackOffset, -16);
    EXPECT_EQ(r.frameSize, 16);
}

// Two int64 variables → frameSize stays a multiple of 16
TEST(regalloc, stack_frame_alignment) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int64, 0});  // offset -8
    func.emit(InitVar{1, VRegType::Int64, 0});  // offset -16

    auto r = allocate(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).stackOffset, -8);
    EXPECT_EQ(r.regMap.at(1).stackOffset, -16);
    EXPECT_EQ(r.frameSize, 16);
}

// -------- Register assignment --------

// Value used only as arg to a single call → assigned to that arg register
TEST(regalloc, arg_register) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Int64, kWide});
    func.emit(CallC{"foo", {0}, {}, {}});

    auto r = allocate(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.frameSize, 0);
}

// Value used as arg by two calls → needs callee-saved register
TEST(regalloc, callee_saved_two_call_uses) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Ptr64, kWide});  // r0 = label
    func.emit(CallC{"puts", {0}, {}, {}});            // first use
    func.emit(CallC{"puts", {0}, {}, {}});            // second use → callee-saved

    auto r = allocate(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
}

// -------- Bug-prone cases --------

// Dead vreg (defined but never used) → not allocated; absent from RegMap
TEST(regalloc, dead_vreg_not_allocated) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Int64, 42});  // never used

    auto r = allocate(func, testPhys);

    EXPECT_EQ(r.regMap.count(0), 0u);
    EXPECT_EQ(r.frameSize, 0);
}

// callee-saved registers exhausted → second vreg spills to stack with correct type size
TEST(regalloc, callee_saved_spill_to_stack) {
    // testPhys has only 1 callee-saved (%rbx); second vreg needing callee-saved spills.
    VFunc func;
    func.emit(MovImm{0, VRegType::Ptr64, kWide});   // r0 def at 0
    func.emit(MovImm{1, VRegType::Int64, kWide});  // r1 def at 1
    func.emit(CallC{"foo", {}, {}, {}});                 // idx 2: intervening call
    func.emit(CallC{"bar", {0}, {}, {}});                // r0 used at 3 → callee-saved → %rbx
    func.emit(CallC{"baz", {1}, {}, {}});                // r1 used at 4 → spills (Int32 stack)

    auto r = allocate(func, testPhys);

    // r0 (live first, same access count) keeps the only callee-saved register
    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    // r1 spills; must use 4-byte slot (Int32), not 8-byte
    ASSERT_TRUE(r.regMap.at(1).isStack());
    EXPECT_EQ(r.regMap.at(1).stackOffset, -16);  // below the %rbx save slot
    EXPECT_EQ(r.regMap.at(1).type, VRegType::Int64);
    EXPECT_EQ(r.frameSize, 16);
}

// -------- Caller-saved registers for values nothing clobbers --------

static const PlnTarget callerPhys = {
    { X86Reg::RDI, X86Reg::RSI }, {}, { X86Reg::RBX }, {}, {}, {}, x86RetRegs, x86Clobbers, { X86Reg::RDI, X86Reg::RSI }
};

// A temporary in a function without calls takes a caller-saved register,
// leaving nothing to save and restore.
TEST(regalloc, temp_without_call_caller_saved) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Int64, kWide});
    func.emit(Add{1, 0, 0, VRegType::Int64});
    func.emit(DerefStore{1, 0, 1, VRegType::Int64});

    auto r = allocate(func, callerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RDI);  // v0 dies at the add
    EXPECT_TRUE(r.usedCalleeSaved.empty());
}

// A value living across a call, or read by one, needs a register the call keeps.
TEST(regalloc, call_clobbered_value_callee_saved) {
    for (bool across : {false, true}) {
        VFunc func;
        func.emit(MovImm{0, VRegType::Ptr64, kWide});
        func.emit(CallC{"f", {0}, {}, {}});
        func.emit(CallC{"g", {0}, {}, {}});
        if (across) func.emit(DerefLoad{1, 0, 0, VRegType::Int64});

        auto r = allocate(func, callerPhys);

        EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX) << across;
    }
}

// A parameter kept in its argument register holds it for its live range.
TEST(regalloc, caller_saved_not_over_param) {
    VFunc func;
    func.params = {{0, VRegType::Int64}};
    func.emit(MovImm{1, VRegType::Int64, kWide});
    func.emit(Add{2, 1, 1, VRegType::Int64});
    func.emit(DerefStore{0, 0, 2, VRegType::Int64});

    auto r = allocate(func, callerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RSI);
    EXPECT_NE(r.regMap.at(2).reg, X86Reg::RDI);
}

// A callee-saved register frees when its value's live range ends.
TEST(regalloc, callee_saved_shared_after_range_ends) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Ptr64, 0});
    func.emit(CallC{"foo", {}, {}, {}});
    func.emit(DerefLoad{1, 0, 0, VRegType::Int64});
    func.emit(MovImm{2, VRegType::Ptr64, 0});
    func.emit(CallC{"bar", {}, {}, {}});
    func.emit(DerefLoad{3, 2, 0, VRegType::Int64});

    auto r = allocate(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RBX);
    EXPECT_EQ(r.usedCalleeSaved, vector<PhysReg>{X86Reg::RBX});
}

// A parameter living across a call takes one callee-saved register, and only
// that one is saved.
TEST(regalloc, param_across_call_saves_one) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}};
    func.emit(CallC{"foo", {}, {}, {}});
    func.emit(DerefLoad{1, 0, 0, VRegType::Int64});
    func.emit(RetPln{{1}, {VRegType::Int64}});
    func.linkBlocks();

    auto r = allocate(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    EXPECT_EQ(r.usedCalleeSaved, vector<PhysReg>{X86Reg::RBX});
}

// When callee-saved registers run short, the value accessed more keeps one.
TEST(regalloc, callee_saved_pressure_keeps_most_used) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Ptr64, 0});
    func.emit(MovImm{1, VRegType::Ptr64, 0});
    func.emit(CallC{"foo", {}, {}, {}});
    func.emit(DerefLoad{2, 1, 0, VRegType::Int64});
    func.emit(DerefLoad{3, 1, 8, VRegType::Int64});
    func.emit(DerefLoad{4, 0, 0, VRegType::Int64});
    func.emit(DerefStore{1, 0, 2, VRegType::Int64});

    auto r = allocate(func, testPhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RBX);
}

// A value read only after a loop gives its caller-saved register up to one
// the loop reads, though no callee-saved register is free either.
TEST(regalloc, caller_saved_pressure_keeps_loop_value) {
    const PlnTarget oneCallerSaved = {
        { X86Reg::RDI, X86Reg::RSI }, {}, {}, {}, {}, {}, x86RetRegs, x86Clobbers,
        { X86Reg::RCX }
    };
    VFunc func;
    func.emit(MovImm{0, VRegType::Int64, kWide});
    func.emit(MovImm{1, VRegType::Int64, kWide});
    func.label("top");
    func.emit(Add{2, 1, 1, VRegType::Int64});
    func.emit(Mov{1, 2, VRegType::Int64});
    func.emit(CondJmp{"top", 1, false});
    func.emit(Add{3, 0, 0, VRegType::Int64});
    func.emit(DerefStore{9, 0, 3, VRegType::Int64});

    auto r = allocate(func, oneCallerSaved);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RCX);
}

// v0, which the outer loop hands to its next iteration, and v1, which the inner
// one only reads, went to the stack for the loop before them.
TEST(regalloc, free_register_in_loop_to_carried_value) {
    const PlnTarget oneCallerSaved = {
        { X86Reg::RDI }, {}, {}, {}, {}, {}, x86RetRegs, x86Clobbers,
        { X86Reg::RCX }
    };
    for (int reads : {2, 5}) {
        VFunc func;
        func.params = {{9, VRegType::Ptr64}};
        func.emit(MovImm{0, VRegType::Int64, kWide});
        func.emit(MovImm{1, VRegType::Int64, kWide});
        func.label("before");
        func.label("dense");
        func.emit(DerefLoad{2, 9, 0, VRegType::Int64});
        func.emit(DerefStore{9, 8, 2, VRegType::Int64});
        func.emit(CondJmp{"dense", 9, false});
        func.label("latch");
        func.emit(CondJmp{"before", 9, false});
        func.label("enter");
        func.emit(Jmp{"outer"});
        func.label("outer");
        for (int i = 0; i < reads; i++) func.emit(DerefStore{9, 8 * i, 0, VRegType::Int64});
        func.emit(Mov{0, 9, VRegType::Int64});
        func.label("inner");
        func.emit(DerefStore{9, 0, 1, VRegType::Int64});
        func.emit(CondJmp{"inner", 9, false});
        func.label("next");
        func.emit(CondJmp{"outer", 9, false});

        func.linkBlocks();
        auto r = allocateRegisters(func, oneCallerSaved, true);

        ASSERT_TRUE(r.regMap.at(0).isStack());
        ASSERT_TRUE(r.regMap.at(1).isStack());
        auto readIn = [&](const string& label) {
            for (auto& b : func.blocks)
                if (b.label == label)
                    for (auto& i : b.instrs)
                        if (auto* st = std::get_if<DerefStore>(&i)) return r.regMap.at(st->src);
            return PhysLoc{};
        };
        EXPECT_EQ(readIn("outer").isStack(), reads == 2);
        EXPECT_EQ(readIn("inner").isStack(), reads == 5);
    }
}

// Convert src: has last_any_use but no call_uses → allocCalleeSavedOrStack path
TEST(regalloc, convert_src_uses_callee_saved) {
    // r0 is used only as Convert source, not directly by a call.
    // It must be in a register (callee-saved) because it's needed by the Convert instruction.
    VFunc func;
    func.emit(MovImm{0, VRegType::Int32,  10});              // r0 def at 0
    func.emit(Convert{1, 0, VRegType::Int32, VRegType::Int64}); // r1 = (int64)r0; r0.last_any_use=1
    func.emit(CallC{"foo", {1}, {}, {}});                             // r1 used by call

    auto r = allocate(func, testPhys);

    // r0: no call_uses, last_any_use>=0, !isVar → allocCalleeSavedOrStack → %rbx
    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    // r1: call_use, no intervening call → arg register %rdi
    ASSERT_FALSE(r.regMap.at(1).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RDI);
    // k=1 callee-saved used → save area = 8 bytes → frameSize = alignUp(8,16) = 16
    EXPECT_EQ(r.frameSize, 16);
}

// -------- Efficiency cases --------

// A variable a literal writes once is read as that constant.
TEST(regalloc, initvar_constant_in_place) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int64, 10});
    func.emit(CallC{"foo", {}, {}, {}});
    func.emit(CallC{"bar", {0}, {}, {}});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isImm);
    EXPECT_EQ(r.regMap.at(0).imm, 10);
    EXPECT_EQ(r.frameSize, 0);
}

// A variable a literal initializes is placed as any value: across a call, in
// a callee-saved register.
TEST(regalloc, initvar_across_call_callee_saved) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int64, 10});
    func.emit(CallC{"foo", {}, {}, {}});
    func.emit(Add{1, 0, 0, VRegType::Int64});
    func.emit(Mov{0, 1, VRegType::Int64});
    func.emit(CallC{"bar", {0}, {}, {}});

    auto r = allocate(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
}

// Add result used directly by call → gets arg register; Add operands go to stack
TEST(regalloc, add_result_as_arg_register) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int64, 10});  // r0: constant, read in place
    func.emit(InitVar{1, VRegType::Int64, 20});  // r1: constant, read in place
    func.emit(Add{2, 0, 1, VRegType::Int64});    // r2 = r0+r1
    func.emit(CallC{"foo", {2}, {}, {}});                 // r2 → %rdi

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    ASSERT_TRUE(r.regMap.at(1).isStack());
    ASSERT_FALSE(r.regMap.at(2).isStack());
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RDI);
}

// Convert result used directly by call → arg register
TEST(regalloc, convert_result_as_arg_register) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int32, 10});              // r0: int32 var
    func.emit(Convert{1, 0, VRegType::Int32, VRegType::Int64}); // r1 = (int64)r0
    func.emit(CallC{"foo", {1}, {}, {}});                             // r1 → %rdi

    auto r = allocate(func, testPhys);

    // r0: a conversion takes no immediate, so a register
    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).type, VRegType::Int32);
    // r1: Convert result, direct call use → arg register
    ASSERT_FALSE(r.regMap.at(1).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RDI);
}

// -------- Block scope slot reuse --------

// Sequential blocks with same-size vars → second block reuses first block's stack slot
TEST(regalloc, block_reuse_same_size) {
    VFunc func;
    // block 1: v0 (Int64) allocated, then freed
    func.emit(BlockEnter{});
    func.emit(InitVar{0, VRegType::Int64, 0});
    func.emit(BlockLeave{{0}});
    // block 2: v1 (Int64) should reuse v0's slot
    func.emit(BlockEnter{});
    func.emit(InitVar{1, VRegType::Int64, 0});
    func.emit(BlockLeave{{1}});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    ASSERT_TRUE(r.regMap.at(1).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, r.regMap.at(1).stackOffset);
    // Only one slot allocated — frameSize should reflect a single Int64 slot, aligned to 16
    EXPECT_EQ(r.frameSize, 16);
}

// Sequential blocks with different-size vars → slots must NOT be shared
TEST(regalloc, block_reuse_size_mismatch) {
    VFunc func;
    // block 1: v0 (Int32)
    func.emit(BlockEnter{});
    func.emit(InitVar{0, VRegType::Int32, 0});
    func.emit(BlockLeave{{0}});
    // block 2: v1 (Int64) — different size, must not reuse v0's slot
    func.emit(BlockEnter{});
    func.emit(InitVar{1, VRegType::Int64, 0});
    func.emit(BlockLeave{{1}});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    ASSERT_TRUE(r.regMap.at(1).isStack());
    EXPECT_NE(r.regMap.at(0).stackOffset, r.regMap.at(1).stackOffset);
}

// Value defined before a call and used after it → needs callee-saved register
TEST(regalloc, callee_saved_across_call) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Ptr64, kWide});  // r0: def at idx 0
    func.emit(CallC{"puts", {}, {}, {}});                // call at idx 1 (between def and use)
    func.emit(MovImm{1, VRegType::Int64, kWide});  // r1: 42
    func.emit(CallC{"printf", {0, 1}, {}, {}});         // r0 used at idx 3

    auto r = allocate(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    // r1: single use, no intervening call between def(idx 2) and use(idx 3)
    ASSERT_FALSE(r.regMap.at(1).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RSI);
}

// Value passed as a call argument and dereferenced again afterward (e.g. a
// struct pointer given to a C out-param call, then read for a field) → the
// call clobbers its own argument register, so the vreg needs a callee-saved
// register rather than living directly in the arg register it was passed in.
TEST(regalloc, callee_saved_call_arg_reused_after_call) {
    VFunc func;
    func.emit(CallC{"calloc", {}, {0}, {VRegType::Ptr64}});  // r0: def at idx 0
    func.emit(CallC{"clock_gettime", {1, 0}, {}, {}});           // r0 used as arg at idx 1
    func.emit(DerefLoad{2, 0, 0, VRegType::Int64});      // r0 dereferenced at idx 2

    auto r = allocate(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
}

// A single return value is bound straight to %rax only when nothing between
// its def and the return could clobber %rax.
TEST(regalloc, ret_value_in_rax_when_adjacent) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Int32, 1});
    func.emit(MovImm{1, VRegType::Int32, 2});
    func.emit(Add{2, 0, 1, VRegType::Int32});
    func.emit(BlockLeave{});
    func.emit(RetPln{{2}, {VRegType::Int32}});

    auto r = allocate(func, testPhys);

    ASSERT_FALSE(r.regMap.at(2).isStack());
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RAX);
}

TEST(regalloc, ret_value_across_call_not_in_rax) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Int32, 1});
    func.emit(MovImm{1, VRegType::Int32, 2});
    func.emit(Add{2, 0, 1, VRegType::Int32});
    func.emit(CallC{"puts", {}, {}, {}});
    func.emit(RetPln{{2}, {VRegType::Int32}});

    auto r = allocate(func, testPhys);

    EXPECT_TRUE(r.regMap.at(2).isStack() || r.regMap.at(2).reg != X86Reg::RAX);
}

// flo64 variable → 8-byte slot at -8(%rbp)
TEST(regalloc, stack_float64) {
    VFunc func;
    func.emit(InitVarF{0, VRegType::Float64, ".LF0"});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -8);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Float64);
    EXPECT_EQ(r.frameSize, 16);
}

// flo32 variable → 4-byte slot at -4(%rbp)
TEST(regalloc, stack_float32) {
    VFunc func;
    func.emit(InitVarF{0, VRegType::Float32, ".LF0"});

    auto r = allocate(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -4);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Float32);
    EXPECT_EQ(r.frameSize, 16);
}

// -------- CallSys argument register table --------

// The x86 target but for float registers, needed here because
// testPhys above only has 2 intArgs -- too narrow to exercise slot 4 (%rcx vs
// %r10) or scratch-register exclusion (%r10/%r11).
static const PlnTarget x86Phys = {
    { X86Reg::RDI, X86Reg::RSI, X86Reg::RDX, X86Reg::RCX, X86Reg::R8, X86Reg::R9 },
    {},
    { X86Reg::RBX, X86Reg::R12, X86Reg::R13, X86Reg::R14, X86Reg::R15 },
    { X86Reg::RDI, X86Reg::RSI, X86Reg::RDX, X86Reg::R10, X86Reg::R8, X86Reg::R9 },
    { X86Reg::R10, X86Reg::R11 },
    {},
    x86RetRegs, x86Clobbers
};

// CallSys's 6 args use the Linux syscall ABI order: slot 3 (0-based) is %r10,
// not %rcx (which CallC/CallPln would use). %r10 is also emitter scratch, so
// that arg must NOT be placed in it.
TEST(regalloc, callsys_arg_register_table) {
    VFunc func;
    func.emit(InitVar{10, VRegType::Int64, 7});
    for (VReg v = 0; v < 6; v++) func.emit(Add{v, 10, 10, VRegType::Int64});
    func.emit(CallSys{1, {0, 1, 2, 3, 4, 5}, {}, {}});

    auto r = allocate(func, x86Phys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RSI);
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RDX);
    EXPECT_NE(r.regMap.at(3).reg, X86Reg::RCX);
    EXPECT_NE(r.regMap.at(3).reg, X86Reg::R10);
    EXPECT_EQ(r.regMap.at(4).reg, X86Reg::R8);
    EXPECT_EQ(r.regMap.at(5).reg, X86Reg::R9);
}

// Same argument shape through CallC instead: slot 3 lands on %rcx, proving
// the argument register table is chosen per call-instruction kind, not fixed.
TEST(regalloc, callc_arg_register_table_uses_rcx) {
    VFunc func;
    func.emit(InitVar{10, VRegType::Int64, 7});
    for (VReg v = 0; v < 6; v++) func.emit(Add{v, 10, 10, VRegType::Int64});
    func.emit(CallC{"f", {0, 1, 2, 3, 4, 5}, {}, {}});

    auto r = allocate(func, x86Phys);

    EXPECT_EQ(r.regMap.at(3).reg, X86Reg::RCX);
}

// A syscall overwrites only %rax, %rcx, %r11 and the argument registers it
// fills: a value bound for %rdi survives one that takes no argument.
TEST(regalloc, value_across_intervening_callsys) {
    for (bool sysArg : {false, true}) {
        VFunc func;
        func.emit(MovImm{0, VRegType::Int64, kWide});
        func.emit(MovImm{1, VRegType::Int64, kWide});
        if (sysArg) func.emit(CallSys{1, {1}, {}, {}});
        else        func.emit(CallSys{1, {}, {}, {}});
        func.emit(CallC{"f", {0}, {}, {}});

        auto r = allocate(func, x86Phys);

        ASSERT_FALSE(r.regMap.at(0).isStack());
        EXPECT_EQ(r.regMap.at(0).reg == X86Reg::RDI, !sysArg) << sysArg;
    }
}

// The 3rd param arrives in %rdx, which the Div overwrites: it is moved out
// when used after the Div, and stays when the Div is its last use.
TEST(regalloc, param_in_rdx_across_divmod) {
    static const VRegType I64 = VRegType::Int64;
    VFunc after;
    after.params = {{0, I64}, {1, I64}, {2, I64}};
    after.emit(Div{3, 0, 1, I64});
    after.emit(Add{4, 3, 2, I64});
    after.emit(RetPln{{4}, {I64}});

    auto r = allocate(after, x86Phys);

    EXPECT_NE(r.regMap.at(2).reg, X86Reg::RDX);
    vector<VInstr> c = code(after);
    auto* in = std::get_if<ParamIn>(&c[0]);
    ASSERT_NE(in, nullptr);
    EXPECT_EQ(in->src, X86Reg::RDX);
    EXPECT_EQ(in->dst, 2);
    EXPECT_TRUE(std::holds_alternative<Div>(c[1]));

    VFunc divisor;
    divisor.params = {{0, I64}, {1, I64}, {2, I64}};
    divisor.emit(Div{3, 0, 2, I64});
    divisor.emit(Add{4, 3, 1, I64});
    divisor.emit(RetPln{{4}, {I64}});

    r = allocate(divisor, x86Phys);

    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RDX);
    EXPECT_TRUE(std::holds_alternative<Div>(code(divisor)[0]));
}

// -------- Float values in XMM registers --------

static const PlnTarget fltPhys = {
    { X86Reg::RDI, X86Reg::RSI }, { X86Reg::XMM0 }, { X86Reg::RBX }, {}, {},
    { X86Reg::XMM10, X86Reg::XMM11, X86Reg::XMM12 },
    x86RetRegs, x86Clobbers
};
static const VRegType F64 = VRegType::Float64;

TEST(regalloc, float_without_call_in_register) {
    VFunc func;
    func.params = {{9, VRegType::Ptr64}};
    func.emit(DerefLoad{0, 9, 0, F64});
    func.emit(Add{1, 0, 0, F64});
    func.emit(RetPln{{1}, {F64}});

    auto r = allocate(func, fltPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::XMM10);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::XMM10);  // v0 dies at the add
    EXPECT_EQ(r.regMap.at(1).homeOffset, 0);
    EXPECT_EQ(r.frameSize, 0);
}

// Kept in a register, it would cost a store and a reload: no cheaper than
// its two stack accesses.
TEST(regalloc, float_read_once_after_call_on_stack) {
    VFunc func;
    func.emit(InitVarF{0, F64, ".LF0"});
    func.emit(Add{1, 0, 0, F64});
    func.emit(CallC{"f", {}, {}, {}});
    func.emit(RetPln{{1}, {F64}});

    auto r = allocate(func, fltPhys);

    EXPECT_TRUE(r.regMap.at(1).isStack());
}

TEST(regalloc, float_read_often_after_call_homed) {
    VFunc func;
    func.emit(InitVarF{0, F64, ".LF0"});
    func.emit(Add{1, 0, 0, F64});      // idx 1
    func.emit(CallC{"f", {}, {}, {}}); // idx 2
    func.emit(Add{2, 1, 1, F64});
    func.emit(Add{3, 2, 1, F64});
    func.emit(RetPln{{3}, {F64}});

    auto r = allocate(func, fltPhys);

    const PhysLoc& v1 = r.regMap.at(1);
    ASSERT_FALSE(v1.isStack());
    EXPECT_LT(v1.homeOffset, 0);
    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 8u);
    auto* save = std::get_if<SaveHome>(&c[2]);
    ASSERT_NE(save, nullptr);
    EXPECT_EQ(save->v, 1);
    EXPECT_TRUE(std::holds_alternative<CallC>(c[3]));
    auto* load = std::get_if<LoadHome>(&c[4]);
    ASSERT_NE(load, nullptr);
    EXPECT_EQ(load->v, 1);
}

// One read inside a loop with a call costs as much as reloading after the
// call each iteration; a second read tips it to a register.
TEST(regalloc, float_loop_weighting) {
    for (bool twice : {false, true}) {
        VFunc func;
        func.emit(InitVarF{0, F64, ".LF0"});
        func.emit(Add{1, 0, 0, F64});
        func.label("top");
        func.emit(CallC{"f", {}, {}, {}});
        if (twice) func.emit(Add{2, 1, 1, F64});
        else       func.emit(Neg{2, 1, F64});
        func.emit(DerefStore{9, 0, 2, F64});
        func.emit(Jmp{"top"});

        auto r = allocate(func, fltPhys);

        EXPECT_EQ(r.regMap.at(1).isStack(), !twice) << twice;
    }
}

// v0 is written at the loop's end and read last at its start: what is computed
// from it there may take its register until then.
TEST(regalloc, float_resting_register_lent) {
    enum Case { rests, readWhile, readAfter, notWritten, writtenWhile };
    for (Case c : {rests, readWhile, readAfter, notWritten, writtenWhile}) {
        VFunc func;
        func.params = {{9, VRegType::Ptr64}};
        func.emit(DerefLoad{2, 9, 0, F64});
        func.emit(DerefLoad{0, 9, 24, F64});
        func.label("top");
        func.emit(Sub{1, 0, 2, F64});
        func.emit(Add{3, 1, 2, F64});
        if (c == readWhile) func.emit(DerefStore{9, 16, 0, F64});
        if (c == writtenWhile) func.emit(Mov{0, 2, F64});
        func.emit(DerefStore{9, 8, 3, F64});
        if (c == readAfter) func.emit(DerefStore{9, 16, 0, F64});
        if (c != notWritten) func.emit(Mov{0, 2, F64});
        func.emit(Jmp{"top"});

        auto r = allocate(func, fltPhys);

        ASSERT_FALSE(r.regMap.at(0).isStack()) << c;
        // The step after takes it on. Written meanwhile, it is lent to the first alone, which ends before.
        EXPECT_EQ(r.regMap.at(1).reg == r.regMap.at(0).reg, c == rests || c == writtenWhile) << c;
        EXPECT_EQ(r.regMap.at(3).reg == r.regMap.at(0).reg, c == rests) << c;
    }
}

// v0 ends where v1 is computed from it, so v1 owns the register it takes on.
TEST(regalloc, float_register_taken_over_is_held) {
    VFunc func;
    func.params = {{9, VRegType::Ptr64}, {0, F64}};
    func.emit(Add{1, 0, 0, F64});
    func.emit(DerefLoad{2, 9, 0, F64});
    func.emit(DerefStore{9, 8, 2, F64});
    func.emit(DerefStore{9, 16, 1, F64});
    func.emit(DerefStore{9, 24, 2, F64});

    auto r = allocate(func, fltPhys);

    ASSERT_FALSE(r.regMap.at(1).isStack());
    EXPECT_NE(r.regMap.at(1).reg, r.regMap.at(2).reg);
}

// The variable's next value, computed while its register is lent, takes another.
TEST(regalloc, float_lent_register_not_taken_back) {
    VFunc func;
    func.params = {{9, VRegType::Ptr64}};
    func.emit(DerefLoad{2, 9, 0, F64});
    func.emit(InitVarF{0, F64, ".LF0"});
    func.label("top");
    func.emit(Sub{1, 0, 2, F64});
    func.emit(Mul{3, 2, 2, F64});
    func.emit(DerefStore{9, 8, 1, F64});
    func.emit(Mov{0, 3, F64});
    func.emit(Jmp{"top"});

    auto r = allocate(func, fltPhys);

    EXPECT_EQ(r.regMap.at(1).reg, r.regMap.at(0).reg);
    ASSERT_FALSE(r.regMap.at(3).isStack());
    EXPECT_NE(r.regMap.at(3).reg, r.regMap.at(0).reg);
}

TEST(regalloc, float_pressure_keeps_densest) {
    static const PlnTarget onePhys = { {}, {}, {}, {}, {}, { X86Reg::XMM10 }, x86RetRegs, x86Clobbers };
    VFunc func;
    func.params = {{9, VRegType::Ptr64}};
    func.emit(DerefLoad{0, 9, 0, F64});
    func.emit(DerefLoad{1, 9, 8, F64});
    func.emit(Add{2, 1, 1, F64});
    func.emit(Add{3, 2, 1, F64});
    func.emit(Add{4, 3, 0, F64});
    func.emit(RetPln{{4}, {F64}});

    auto r = allocate(func, onePhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::XMM10);
}

// v0 is accessed more in all, but not by the second loop.
TEST(regalloc, float_pressure_keeps_loop_value) {
    const PlnTarget oneReg = { {}, {}, {}, {}, {}, {}, x86RetRegs, x86Clobbers, {}, { X86Reg::XMM0 } };
    VFunc func;
    func.params = {{9, VRegType::Ptr64}};
    func.emit(DerefLoad{0, 9, 0, F64});
    func.label("first");
    for (int i = 0; i < 4; i++) func.emit(DerefStore{9, 8 * i, 0, F64});
    func.emit(CondJmp{"first", 9, false});
    func.label("second");
    func.emit(DerefLoad{1, 9, 0, F64});
    func.emit(DerefStore{9, 8, 1, F64});
    func.emit(DerefStore{9, 16, 1, F64});
    func.emit(CondJmp{"second", 9, false});
    func.emit(DerefStore{9, 24, 0, F64});

    auto r = allocate(func, oneReg);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::XMM0);
}

TEST(regalloc, float_address_taken_on_stack) {
    VFunc func;
    func.emit(InitVarF{0, F64, ".LF0"});
    func.emit(LeaLocal{1, 0});
    func.emit(Add{2, 0, 0, F64});
    func.emit(CallC{"f", {1, 2}, {}, {}});

    auto r = allocate(func, fltPhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
}

// Only a variable whose address is taken stays on the stack.
TEST(regalloc, int_address_taken_on_stack) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int64, 1});
    func.emit(InitVar{1, VRegType::Int64, 2});
    func.emit(LeaLocal{2, 0});
    func.emit(Add{3, 0, 1, VRegType::Int64});
    func.emit(Mov{1, 3, VRegType::Int64});
    func.emit(CallC{"f", {2, 1}, {}, {}});

    auto r = allocate(func, testPhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_FALSE(r.regMap.at(0).inPlace());
    EXPECT_FALSE(r.regMap.at(1).isStack());
}

// A param arriving in an XMM arg register is copied to its register, and to
// its home slot too when it lives across a call.
TEST(regalloc, float_param_homed) {
    VFunc func;
    func.params = {{0, F64}};
    func.emit(CallC{"f", {}, {}, {}});
    func.emit(Add{1, 0, 0, F64});
    func.emit(Add{2, 1, 0, F64});
    func.emit(RetPln{{2}, {F64}});

    auto r = allocate(func, fltPhys);

    const PhysLoc& p = r.regMap.at(0);
    ASSERT_FALSE(p.isStack());
    EXPECT_LT(p.homeOffset, 0);
    vector<VInstr> c = code(func);
    ASSERT_GE(c.size(), 4u);
    auto* toReg = std::get_if<ParamIn>(&c[0]);
    auto* toHome = std::get_if<ParamIn>(&c[1]);
    ASSERT_NE(toReg, nullptr);
    ASSERT_NE(toHome, nullptr);
    EXPECT_EQ(toReg->dst, 0);
    EXPECT_FALSE(toReg->toHome);
    EXPECT_EQ(toHome->dst, 0);
    EXPECT_TRUE(toHome->toHome);
    EXPECT_TRUE(std::holds_alternative<CallC>(c[2]));
    auto* load = std::get_if<LoadHome>(&c[3]);
    ASSERT_NE(load, nullptr);
    EXPECT_EQ(load->v, 0);
}

// -------- Preferred registers --------

// A subtraction's result may not share its right operand's register, which it
// would overwrite before reading, but may its left one's; an addition's may
// share either, as its operands swap.
TEST(regalloc, result_shares_dying_operand_only_where_safe) {
    for (bool commutes : {false, true}) {
        VFunc func;
        func.params = {{0, VRegType::Int64}, {1, VRegType::Int64}};
        if (commutes) func.emit(Add{2, 1, 0, VRegType::Int64});
        else          func.emit(Sub{2, 1, 0, VRegType::Int64});
        func.emit(CallPln{"g", {2}, {}, {}});

        auto r = allocate(func, testPhys);

        EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
        EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RSI);
        EXPECT_EQ(r.regMap.at(2).reg, commutes ? X86Reg::RDI : X86Reg::RSI);
    }
}

static const PlnTarget fltCallerPhys = {
    { X86Reg::RDI }, { X86Reg::XMM0, X86Reg::XMM1 }, { X86Reg::RBX }, {}, {},
    { X86Reg::XMM10 }, x86RetRegs, x86Clobbers, {}, { X86Reg::XMM0, X86Reg::XMM1 }
};

// With no call in between, a call's float result stays in its return
// register, and a value computed from it there is passed on in place.
TEST(regalloc, float_result_and_argument_in_their_registers) {
    VFunc func;
    func.emit(CallC{"f", {}, {0}, {F64}});
    func.emit(InitVarF{1, F64, ".LF0"});
    func.emit(Add{2, 1, 0, F64});
    func.emit(CallC{"g", {2}, {}, {}});

    auto r = allocate(func, fltCallerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::XMM0);
    EXPECT_EQ(r.regMap.at(1).memLabel, ".LF0");  // the add reads it there
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::XMM0);
    EXPECT_TRUE(r.usedCalleeSaved.empty());
}

// A call's result may take the register of an argument the call reads last.
TEST(regalloc, call_result_reuses_dying_argument_register) {
    VFunc func;
    func.emit(CallC{"f", {}, {0}, {F64}});
    func.emit(CallC{"g", {0}, {1}, {F64}});
    func.emit(RetPln{{1}, {F64}});

    auto r = allocate(func, fltCallerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::XMM0);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::XMM0);
}

// -------- Values read where they were loaded from --------

// The pointer lives up to the reader, so the reader's result cannot take its register.
TEST(regalloc, load_read_once_stays_in_memory) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}, {1, VRegType::Int64}};
    func.emit(DerefLoad{2, 0, 8, VRegType::Int64});
    func.emit(Add{3, 1, 2, VRegType::Int64});
    func.emit(CallPln{"g", {3}, {}, {}});

    auto r = allocate(func, testPhys);

    const PhysLoc& v = r.regMap.at(2);
    ASSERT_TRUE(v.isLoadedFrom());
    EXPECT_EQ(v.memBase, X86Reg::RDI);
    EXPECT_EQ(v.memOffset, 8);
    EXPECT_NE(r.regMap.at(3).reg, X86Reg::RDI);
}

// When the pointer goes to the stack, the load is not folded: its value takes
// a register rather than following the pointer to the stack.
TEST(regalloc, load_with_spilled_pointer_unfolded) {
    VFunc func;
    const VRegType I64 = VRegType::Int64;
    func.params = {{0, VRegType::Ptr64}, {1, VRegType::Ptr64}};
    func.emit(CallC{"f", {}, {}, {}});
    func.emit(DerefLoad{2, 0, 0, I64});
    func.emit(DerefLoad{3, 1, 0, I64});
    func.emit(Add{4, 2, 3, I64});
    func.emit(DerefLoad{5, 0, 8, I64});
    func.emit(Add{6, 4, 5, I64});
    func.emit(DerefLoad{7, 0, 16, I64});
    func.emit(Add{8, 6, 7, I64});
    func.emit(RetPln{{8}, {I64}});

    auto r = allocate(func, callerPhys);

    ASSERT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    ASSERT_TRUE(r.regMap.at(1).isStack());
    EXPECT_FALSE(r.regMap.at(3).isStack());
}

TEST(regalloc, load_not_folded) {
    // Read twice.
    {
        VFunc func;
        func.params = {{0, VRegType::Ptr64}};
        func.emit(DerefLoad{1, 0, 0, VRegType::Int64});
        func.emit(Add{2, 1, 1, VRegType::Int64});
        func.emit(Add{3, 2, 1, VRegType::Int64});
        func.emit(RetPln{{3}, {VRegType::Int64}});
        EXPECT_FALSE(allocate(func, testPhys).regMap.at(1).isLoadedFrom());
    }
    // Read by an instruction that needs it in a register.
    {
        VFunc func;
        func.params = {{0, VRegType::Ptr64}};
        func.emit(DerefLoad{1, 0, 0, VRegType::Int64});
        func.emit(RetPln{{1}, {VRegType::Int64}});
        EXPECT_FALSE(allocate(func, testPhys).regMap.at(1).isLoadedFrom());
    }
}

// An indexed load keeps its index register too.
TEST(regalloc, indexed_load_stays_in_memory) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}, {1, VRegType::Int64}, };
    func.emit(MovImm{2, VRegType::Int32, 1});
    func.emit(DerefLoadIdx{3, 0, 1, 4, -4, VRegType::Int32});
    func.emit(Add{4, 2, 3, VRegType::Int32});
    func.emit(RetPln{{4}, {VRegType::Int32}});

    auto r = allocate(func, callerPhys);

    const PhysLoc& v = r.regMap.at(3);
    ASSERT_TRUE(v.isLoadedFrom());
    EXPECT_EQ(v.memBase, X86Reg::RDI);
    EXPECT_EQ(v.memIndex, X86Reg::RSI);
    EXPECT_EQ(v.memScale, 4);
    EXPECT_EQ(v.memOffset, -4);
}

TEST(x86, operand_where_loaded_from) {
    PhysLoc loc{NoReg, VRegType::Float32};
    loc.memBase = X86Reg::RSI;
    EXPECT_EQ(srcOperand(loc, X86Frame{}), "(%rsi)");
    loc.memOffset = -8;
    loc.memIndex = X86Reg::RCX;
    loc.memScale = 4;
    EXPECT_EQ(srcOperand(loc, X86Frame{}), "-8(%rsi, %rcx, 4)");
}

// -------- Constants in place --------

// With no live range to keep, a constant is an immediate to every reader, far or near.
TEST(regalloc, constant_immediate_to_every_reader) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}, {1, VRegType::Int64}};
    func.emit(MovImm{2, VRegType::Int64, -7});
    func.emit(CallC{"f", {}, {}, {}});
    func.emit(DerefStore{0, 0, 2, VRegType::Int64});
    func.emit(Cmp{3, "<", 1, 2, VRegType::Int64});
    func.emit(CallC{"g", {2, 3}, {}, {}});

    auto r = allocate(func, testPhys);

    const PhysLoc& c = r.regMap.at(2);
    ASSERT_TRUE(c.isImm);
    EXPECT_EQ(c.imm, -7);
}

TEST(regalloc, constant_not_immediate) {
    // A divisor is no immediate.
    {
        VFunc func;
        func.params = {{0, VRegType::Int64}};
        func.emit(MovImm{1, VRegType::Int64, 3});
        func.emit(Div{2, 0, 1, VRegType::Int64});
        func.emit(RetPln{{2}, {VRegType::Int64}});
        EXPECT_FALSE(allocate(func, testPhys).regMap.at(1).isImm);
    }
    // A 64-bit value no sign-extended 32 bits hold.
    {
        VFunc func;
        func.params = {{0, VRegType::Int64}};
        func.emit(MovImm{1, VRegType::Int64, kWide});
        func.emit(Add{2, 0, 1, VRegType::Int64});
        func.emit(RetPln{{2}, {VRegType::Int64}});
        EXPECT_FALSE(allocate(func, testPhys).regMap.at(1).isImm);
    }
}

// A float constant is read at its label, unless something writes it again.
TEST(regalloc, float_constant_at_label) {
    for (bool written : {false, true}) {
        VFunc func;
        func.params = {{0, F64}};
        func.emit(InitVarF{1, F64, ".LF0"});
        if (written) func.emit(Mov{1, 0, F64});
        func.emit(Mul{2, 0, 1, F64});
        func.emit(CallC{"g", {2, 1}, {}, {}});

        auto r = allocate(func, fltPhys);

        EXPECT_EQ(r.regMap.at(1).memLabel, written ? "" : ".LF0") << written;
    }
}

// Two flo32 are packed in the low one's register where it dies there.
TEST(regalloc, pack_shares_low_register) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}};
    func.emit(DerefLoad{1, 0, 0, VRegType::Float32});
    func.emit(DerefLoad{2, 0, 4, VRegType::Float32});
    func.emit(Add{3, 1, 2, VRegType::Float32});
    func.emit(PackF32x2{4, 3, 2});
    func.emit(RetPln{{4}, {F64}});

    auto r = allocate(func, fltCallerPhys);

    EXPECT_EQ(r.regMap.at(4).reg, r.regMap.at(3).reg);
}

// -------- Math calls as instructions --------

static const VRegType F32 = VRegType::Float32;

TEST(transform, math_calls_expanded) {
    VFunc func;
    func.params = {{0, F32}, {1, F64}};
    func.emit(CallC{"fabsf", {0}, {2}, {F32}});
    func.emit(CallC{"sqrt", {1}, {3}, {F64}});
    func.emit(CallC{"sqrtf", {1}, {4}, {F64}});        // not C's sqrtf
    func.emit(CallC{"fabs", {1}, {5}, {F64}, 0});      // through a pointer
    func.linkBlocks();

    expandMathCalls(func, x86Target);

    vector<VInstr> c = code(func);
    EXPECT_TRUE(std::holds_alternative<Abs>(c[0]));
    auto* sq = std::get_if<Sqrt>(&c[1]);
    ASSERT_NE(sq, nullptr);
    EXPECT_EQ(sq->fallback, "sqrt");
    EXPECT_EQ(sq->type, F64);
    EXPECT_TRUE(std::holds_alternative<CallC>(c[2]));
    EXPECT_TRUE(std::holds_alternative<CallC>(c[3]));

    // A target without the instructions keeps the calls.
    VFunc other;
    other.emit(CallC{"fabsf", {0}, {1}, {F32}});
    expandMathCalls(other, testPhys);
    EXPECT_TRUE(std::holds_alternative<CallC>(code(other)[0]));
}

// A copy of a known size is the widest moves first, then narrower ones for the
// rest; one past the limit, of an unknown size or whose result is read stays.
TEST(transform, copies_expanded) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}, {1, VRegType::Ptr64}, {2, VRegType::Uint64}};
    func.emit(MovImm{3, VRegType::Uint64, 23});
    func.emit(CallC{"memcpy", {0, 1, 3}, {}, {}});
    func.emit(MovImm{4, VRegType::Uint64, 257});
    func.emit(CallC{"memcpy", {0, 1, 4}, {}, {}});
    func.emit(CallC{"memcpy", {0, 1, 2}, {}, {}});
    func.emit(CallC{"memcpy", {0, 1, 3}, {5}, {VRegType::Ptr64}});
    func.linkBlocks();

    expandCopies(func, x86Target);

    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 13u);
    vector<pair<int, VRegType>> moves;
    for (int k = 1; k < 9; k += 2) {
        auto* l = std::get_if<DerefLoad>(&c[k]);
        auto* st = std::get_if<DerefStore>(&c[k + 1]);
        ASSERT_NE(l, nullptr);
        ASSERT_NE(st, nullptr);
        EXPECT_EQ(l->ptr, 1);
        EXPECT_EQ(st->ptr, 0);
        EXPECT_EQ(st->src, l->dst);
        EXPECT_EQ(l->offset, st->offset);
        EXPECT_GT(l->dst, 5);
        moves.push_back({l->offset, l->type});
    }
    EXPECT_EQ(moves, (vector<pair<int, VRegType>>{{0, VRegType::Vec128}, {16, VRegType::Int32},
                                                 {20, VRegType::Int16}, {22, VRegType::Int8}}));
    EXPECT_TRUE(std::holds_alternative<CallC>(c[10]));
    EXPECT_TRUE(std::holds_alternative<CallC>(c[11]));
    EXPECT_TRUE(std::holds_alternative<CallC>(c[12]));
}

// Offsets from an address made once from a pointer made once add up; an
// address left unread goes. A pointer written twice keeps its address.
TEST(transform, addr_offsets_folded) {
    VFunc func;
    const VRegType I32 = VRegType::Int32, P = VRegType::Ptr64;
    func.params = {{0, P}};
    func.emit(CalcAddr{1, 0, 16});
    func.emit(CalcAddr{2, 1, 4});
    func.emit(DerefLoad{3, 2, 8, I32});
    func.emit(DerefStore{1, 0, 3, I32});
    func.emit(MovImm{4, P, 0});
    func.emit(Mov{4, 0, P});
    func.emit(CalcAddr{5, 4, 8});
    func.emit(DerefLoad{6, 5, 0, I32});
    func.emit(RetPln{{6}, {I32}});
    func.linkBlocks();

    foldAddrOffsets(func);

    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 7u);
    auto* l = std::get_if<DerefLoad>(&c[0]);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(l->ptr, 0);
    EXPECT_EQ(l->offset, 28);
    auto* st = std::get_if<DerefStore>(&c[1]);
    ASSERT_NE(st, nullptr);
    EXPECT_EQ(st->ptr, 0);
    EXPECT_EQ(st->offset, 16);
    auto* ca = std::get_if<CalcAddr>(&c[4]);
    ASSERT_NE(ca, nullptr);
    EXPECT_EQ(ca->ptr, 4);
    EXPECT_EQ(std::get<DerefLoad>(c[5]).ptr, 5);
}

// Each instruction reading a frame block's address gets it computed right
// before it.
TEST(transform, frame_addrs_rematerialized) {
    VFunc func;
    const VRegType I32 = VRegType::Int32;
    func.frameBlocks.push_back({8, 4});
    func.emit(FrameAddr{0, 0});
    func.emit(CallC{"f", {0}, {}, {}});
    func.emit(MovImm{1, I32, 7});
    func.emit(DerefStore{0, 4, 1, I32});
    func.emit(DerefLoad{2, 0, 4, I32});
    func.emit(RetPln{{2}, {I32}});
    func.linkBlocks();

    rematFrameAddrs(func);

    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 9u);
    auto again = [&](int k, VReg read) {
        auto* fa = std::get_if<FrameAddr>(&c[k]);
        ASSERT_NE(fa, nullptr);
        EXPECT_EQ(fa->block, 0);
        EXPECT_EQ(fa->dst, read);
        EXPECT_GT(fa->dst, 2);
    };
    again(1, std::get<CallC>(c[2]).args[0]);
    again(4, std::get<DerefStore>(c[5]).ptr);
    again(6, std::get<DerefLoad>(c[7]).ptr);
}

// Only a comparison the next instruction's jump alone reads is fused with it.
TEST(transform, cmp_jmps_fused) {
    VFunc func;
    const VRegType I32 = VRegType::Int32;
    func.params = {{0, I32}, {1, I32}};
    func.emit(Cmp{2, "<", 0, 1, I32});
    func.emit(CondJmp{".L1", 2, true});
    func.label(".L1");
    func.emit(Cmp{3, "==", 0, 1, I32});
    func.emit(CondJmp{".L2", 3, false});
    func.label(".L2");
    func.emit(Cmp{4, "!=", 0, 1, I32});
    func.emit(Add{5, 0, 1, I32});
    func.emit(CondJmp{".L3", 4, true});
    func.label(".L3");
    func.emit(RetPln{{3, 5}, {VRegType::Uint8, I32}});
    func.linkBlocks();

    fuseCmpJmps(func);

    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 7u);
    auto* cj = std::get_if<CmpJmp>(&c[0]);
    ASSERT_NE(cj, nullptr);
    EXPECT_EQ(cj->label, ".L1");
    EXPECT_EQ(cj->op, "<");
    EXPECT_EQ(cj->lhs, 0);
    EXPECT_EQ(cj->rhs, 1);
    EXPECT_TRUE(cj->jumpIfFalse);
    EXPECT_TRUE(std::holds_alternative<Cmp>(c[1]));      // also returned
    EXPECT_TRUE(std::holds_alternative<CondJmp>(c[2]));
    EXPECT_TRUE(std::holds_alternative<Cmp>(c[3]));      // not right before its jump
    EXPECT_TRUE(std::holds_alternative<CondJmp>(c[5]));
}

// A square root keeps around its rare call the registers of the values that
// live past it, but not its own result's.
TEST(regalloc, sqrt_saves_live_registers) {
    VFunc func;
    func.params = {{0, F32}, {1, VRegType::Int64}};
    func.emit(Sqrt{2, 0, F32, "sqrtf"});
    func.emit(MovImm{3, VRegType::Int64, 1});
    func.emit(Add{4, 1, 3, VRegType::Int64});
    func.emit(RetPln{{2, 4}, {F32, VRegType::Int64}});
    func.linkBlocks();

    auto r = allocate(func, x86Target);

    const Sqrt* sq = nullptr;
    for (auto& instr : func.blocks[0].instrs)
        if (auto* s = std::get_if<Sqrt>(&instr)) sq = s;
    ASSERT_NE(sq, nullptr);
    EXPECT_EQ(sq->saved, vector<PhysReg>{r.regMap.at(1).reg});
}

// -------- Stores forwarded within a frame block --------

// A returned struct: three fields stored, two read back and one more.
static VFunc structReturn()
{
    VFunc func;
    func.params = {{0, F32}, {1, F32}, {2, F32}};
    func.frameBlocks.push_back({12, 4});
    func.emit(FrameAddr{3, 0});
    func.emit(DerefStore{3, 0, 0, F32});
    func.emit(DerefStore{3, 4, 1, F32});
    func.emit(DerefStore{3, 8, 2, F32});
    func.emit(DerefLoad{4, 3, 0, F32});
    func.emit(DerefLoad{5, 3, 4, F32});
    func.emit(PackF32x2{6, 4, 5});
    func.emit(DerefLoad{7, 3, 8, F32});
    func.emit(RetPln{{6, 7}, {F64, F32}, true});
    func.linkBlocks();
    return func;
}

TEST(transform, returned_struct_not_built) {
    VFunc func = structReturn();
    forwardFrameStores(func);

    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 5u);
    auto* x = std::get_if<Copy>(&c[0]);
    ASSERT_NE(x, nullptr);
    EXPECT_EQ(x->dst, 4);
    EXPECT_EQ(x->src, 0);
    EXPECT_TRUE(func.frameBlocks.empty());
}

TEST(transform, store_kept) {
    // The address escapes into a call.
    {
        VFunc func = structReturn();
        func.blocks[0].instrs.insert(func.blocks[0].instrs.begin() + 4, CallC{"f", {3}, {}, {}});
        forwardFrameStores(func);
        EXPECT_EQ(func.frameBlocks.size(), 1u);
        EXPECT_TRUE(std::holds_alternative<DerefLoad>(code(func)[5]));
    }
    // The value stored is changed before the load.
    {
        VFunc func = structReturn();
        func.blocks[0].instrs.insert(func.blocks[0].instrs.begin() + 4, Mov{0, 1, F32});
        forwardFrameStores(func);
        EXPECT_TRUE(std::holds_alternative<DerefLoad>(code(func)[5]));
    }
    // A store over part of the place.
    {
        VFunc func = structReturn();
        func.blocks[0].instrs.insert(func.blocks[0].instrs.begin() + 4, DerefStore{3, 2, 9, VRegType::Int16});
        forwardFrameStores(func);
        EXPECT_TRUE(std::holds_alternative<DerefLoad>(code(func)[5]));
    }
}

// Two floats packed as a returned struct's eightbyte, through an inlined
// call's copy, are read back as the halves; the packing then goes.
static VFunc packedStore()
{
    VFunc func;
    func.params = {{0, F32}, {1, F32}};
    func.frameBlocks = {{8, 4}};
    func.emit(PackF32x2{2, 0, 1});
    func.emit(Copy{3, 2, VRegType::Float64});
    func.emit(FrameAddr{4, 0});
    func.emit(DerefStore{4, 0, 3, VRegType::Float64});
    func.emit(DerefLoad{5, 4, 0, F32});
    func.emit(DerefLoad{6, 4, 4, F32});
    func.emit(Sub{7, 5, 6, F32});
    func.emit(RetPln{{7}, {F32}});
    func.linkBlocks();
    return func;
}

TEST(transform, packed_halves_forwarded) {
    VFunc func = packedStore();
    forwardFrameStores(func);
    removeDeadDefs(func);

    EXPECT_TRUE(func.frameBlocks.empty());
    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 4u);
    auto* lo = std::get_if<Copy>(&c[0]);
    auto* hi = std::get_if<Copy>(&c[1]);
    ASSERT_NE(lo, nullptr);
    ASSERT_NE(hi, nullptr);
    EXPECT_EQ(lo->src, 0);
    EXPECT_EQ(hi->src, 1);
}

TEST(transform, packed_half_changed) {
    VFunc func = packedStore();
    func.blocks[0].instrs.insert(func.blocks[0].instrs.begin() + 4, Mov{1, 0, F32});
    forwardFrameStores(func);
    EXPECT_EQ(func.frameBlocks.size(), 1u);
    EXPECT_TRUE(std::holds_alternative<DerefLoad>(code(func)[6]));
}

// The shape of an inlined call's early return: a flag still at its initial
// value is copied to the result, which the block jumped to tests first.
static VFunc earlyReturn(long long init)
{
    const VRegType U8 = VRegType::Uint8, I32 = VRegType::Int32;
    VFunc func;
    func.name = "f";
    func.params = {{0, I32}};
    func.emit(InitVar{1, U8, init});
    func.emit(Cmp{2, "<", 0, 0, I32});
    func.emit(CondJmp{"else", 2, true});
    func.emit(Mov{3, 1, U8});
    func.emit(Jmp{"end"});
    func.label("else");
    func.emit(MovImm{4, U8, 1});
    func.emit(Mov{3, 4, U8});
    func.label("end");
    func.emit(CondJmp{"skip", 3, true});
    func.emit(RetPln{{0}, {I32}});
    func.label("skip");
    func.emit(RetPln{{0}, {I32}});
    func.linkBlocks();
    return func;
}

// while a < b { while c < b { c + 1 -> c; } a + 1 -> a; }, each loop entered by a jump to its test.
static VFunc nestedLoops()
{
    const VRegType I32 = VRegType::Int32;
    VFunc func;
    func.params = {{0, I32}, {1, I32}, {2, I32}};
    func.emit(Jmp{"outer_test"});
    func.label("outer");
    func.emit(Jmp{"inner_test"});
    func.label("inner");
    func.emit(MovImm{3, I32, 1});
    func.emit(Add{2, 2, 3, I32});
    func.label("inner_test");
    func.emit(CmpJmp{"inner", "<", 2, 1, I32, false});
    func.label("outer_next");
    func.emit(MovImm{4, I32, 1});
    func.emit(Add{0, 0, 4, I32});
    func.label("outer_test");
    func.emit(CmpJmp{"outer", "<", 0, 1, I32, false});
    func.label("end");
    func.emit(RetPln{{2}, {I32}});
    func.linkBlocks();
    return func;
}

TEST(transform, loop_heads_know_loops_inside) {
    EXPECT_EQ(nestedLoops().loopHeads(), (std::map<string, bool>{{"inner", false}, {"outer", true}}));
}

TEST(transform, outer_loop_entered_by_one_jump) {
    VFunc func = nestedLoops();
    duplicateLoopTails(func);
    // The outer one leaves on the opposite condition and falls into the body.
    auto& leave = std::get<CmpJmp>(func.blocks[0].instrs.back());
    EXPECT_EQ(leave.label, "end");
    EXPECT_TRUE(leave.jumpIfFalse);
    ASSERT_EQ(func.blocks[1].label, "outer");
    // The inner one is jumped to, with a jump out of its own.
    auto& enter = std::get<CmpJmp>(func.blocks[1].instrs.back());
    EXPECT_EQ(enter.label, "inner");
    EXPECT_FALSE(enter.jumpIfFalse);
    EXPECT_EQ(std::get<Jmp>(func.blocks[2].instrs.back()).label, "outer_next");
}

TEST(transform, jump_threaded_to_taken) {
    VFunc func = earlyReturn(0);
    threadJumps(func);
    EXPECT_EQ(std::get<Jmp>(func.blocks[1].instrs.back()).label, "skip");
    ASSERT_EQ(func.blocks[1].succs.size(), 1u);
    EXPECT_EQ(func.blocks[func.blocks[1].succs[0]].label, "skip");
}

TEST(transform, jump_threaded_to_fallthrough) {
    VFunc func = earlyReturn(256 + 1);  // the low byte only
    threadJumps(func);
    EXPECT_NE(std::get<Jmp>(func.blocks[1].instrs.back()).label, "skip");
    // Both ways know the result, so the test of it goes.
    for (auto& b : func.blocks) EXPECT_NE(b.label, "end");
}

TEST(transform, jump_kept_when_unknown) {
    VFunc func = earlyReturn(0);
    func.blocks[1].instrs.insert(func.blocks[1].instrs.begin(), CallPln{"g", {}, {1}, {VRegType::Uint8}});
    threadJumps(func);
    EXPECT_EQ(std::get<Jmp>(func.blocks[1].instrs.back()).label, "end");
}

// After the jump is threaded, the copy to the result is read on no path; the
// flag's initialization, overwritten unread, stays a declaration.
TEST(transform, dead_defs_across_blocks) {
    VFunc func = earlyReturn(0);
    func.blocks[0].instrs.insert(func.blocks[0].instrs.begin(), InitVar{1, VRegType::Uint8, 0});
    threadJumps(func);
    removeDeadDefs(func);
    EXPECT_TRUE(std::holds_alternative<DeclVar>(func.blocks[0].instrs[0]));
    EXPECT_TRUE(std::holds_alternative<DeclVar>(func.blocks[0].instrs[1]));
    ASSERT_EQ(func.blocks[1].instrs.size(), 1u);
    EXPECT_TRUE(std::holds_alternative<Mov>(func.blocks[2].instrs[1]));  // read at "end"
}

TEST(transform, address_taken_def_kept) {
    VFunc func = earlyReturn(0);
    func.blocks[0].instrs.insert(func.blocks[0].instrs.begin(), InitVar{1, VRegType::Uint8, 0});
    func.blocks[0].instrs.insert(func.blocks[0].instrs.begin() + 1, LeaLocal{5, 1});
    threadJumps(func);
    removeDeadDefs(func);
    EXPECT_TRUE(std::holds_alternative<InitVar>(func.blocks[0].instrs[0]));
    EXPECT_EQ(std::get<Jmp>(func.blocks[1].instrs.back()).label, "end");
}

// A load of another width stays, and keeps its block; a block emptied of
// loads goes, and the blocks after it move down.
TEST(transform, frame_blocks_renumbered) {
    VFunc func;
    func.params = {{0, VRegType::Int32}};
    func.frameBlocks = {{4, 4}, {8, 8}};
    func.emit(FrameAddr{1, 0});
    func.emit(DerefStore{1, 0, 0, VRegType::Int32});
    func.emit(DerefLoad{2, 1, 0, VRegType::Int32});
    func.emit(FrameAddr{3, 1});
    func.emit(DerefStore{3, 0, 0, VRegType::Int32});
    func.emit(DerefLoad{4, 3, 0, VRegType::Int64});
    func.emit(RetPln{{2}, {VRegType::Int32}});
    func.linkBlocks();

    forwardFrameStores(func);

    ASSERT_EQ(func.frameBlocks.size(), 1u);
    EXPECT_EQ(func.frameBlocks[0].size, 8);
    vector<VInstr> c = code(func);
    ASSERT_EQ(c.size(), 5u);
    EXPECT_TRUE(std::holds_alternative<Copy>(c[0]));
    auto* fa = std::get_if<FrameAddr>(&c[1]);
    ASSERT_NE(fa, nullptr);
    EXPECT_EQ(fa->block, 0);
    EXPECT_TRUE(std::holds_alternative<DerefLoad>(c[3]));
}

// Only signed integers take the less/greater codes; unsigned, pointers, and
// floats (ucomis* sets CF/ZF) take below/above.
TEST(x86, setcc_for_op_by_type) {
    EXPECT_STREQ(setCCForOp("<",  VRegType::Int32),   "setl");
    EXPECT_STREQ(setCCForOp(">=", VRegType::Int8),    "setge");
    EXPECT_STREQ(setCCForOp("<",  VRegType::Uint32),  "setb");
    EXPECT_STREQ(setCCForOp("<=", VRegType::Uint8),   "setbe");
    EXPECT_STREQ(setCCForOp(">",  VRegType::Ptr64),   "seta");
    EXPECT_STREQ(setCCForOp(">=", VRegType::Float64), "setae");
    EXPECT_STREQ(setCCForOp("==", VRegType::Uint64),  "sete");
    EXPECT_STREQ(setCCForOp("!=", VRegType::Int64),   "setne");
}

// -------- Frame blocks --------

// Blocks go below the callee-saved save area, so its shift can't misalign them.
TEST(regalloc, frame_block_below_callee_saved) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Ptr64, kWide});
    func.emit(CallC{"puts", {0}, {}, {}});
    func.emit(CallC{"puts", {0}, {}, {}});
    func.frameBlocks.push_back({4, 16});
    func.frameBlocks.push_back({3, 1});
    func.emit(FrameAddr{1, 0});
    func.emit(FrameAddr{2, 1});

    auto r = allocate(func, testPhys);

    ASSERT_EQ(r.usedCalleeSaved.size(), 1u);
    EXPECT_EQ(r.frameBlockOffsets.at(0), -16);
    EXPECT_EQ(r.frameBlockOffsets.at(1), -19);
    EXPECT_EQ(r.frameSize, 32);
}


// -------- Control-flow graph --------

// A label starts a block, a jump or return ends one; a conditional jump also
// falls through. The entry block is never a jump's target.
TEST(cfg, blocks_and_successors) {
    static const VRegType I64 = VRegType::Int64;
    VFunc func;
    func.label("top");
    func.emit(MovImm{0, I64, 1});
    func.emit(CondJmp{"else", 0, true});
    func.emit(MovImm{1, I64, 2});
    func.emit(Jmp{"end"});
    func.label("else");
    func.emit(MovImm{2, I64, 3});
    func.label("end");
    func.emit(CondJmp{"top", 0, false});
    func.emit(RetPln{{}, {}});
    func.linkBlocks();

    ASSERT_EQ(func.blocks.size(), 6u);
    EXPECT_TRUE(func.blocks[0].instrs.empty());
    EXPECT_EQ(func.blocks[0].succs, vector<int>{1});
    EXPECT_EQ(func.blocks[1].label, "top");
    EXPECT_EQ(func.blocks[1].succs, (vector<int>{3, 2}));
    EXPECT_EQ(func.blocks[2].succs, vector<int>{4});
    EXPECT_EQ(func.blocks[3].label, "else");
    EXPECT_EQ(func.blocks[3].succs, vector<int>{4});
    EXPECT_EQ(func.blocks[4].label, "end");
    EXPECT_EQ(func.blocks[4].succs, (vector<int>{1, 5}));
    EXPECT_TRUE(func.blocks[5].succs.empty());
}

// A value read at the top of a loop lives around the back edge, so across the
// call at the bottom: no caller-saved register holds it.
TEST(regalloc, live_around_back_edge) {
    static const VRegType I64 = VRegType::Int64;
    VFunc func;
    func.emit(MovImm{0, I64, kWide});
    func.label("top");
    func.emit(Add{1, 0, 0, I64});
    func.emit(CallC{"g", {1}, {}, {}});
    func.emit(CallC{"h", {}, {}, {}});
    func.emit(MovImm{2, I64, kWide});
    func.emit(CondJmp{"top", 2, false});
    func.emit(RetPln{{}, {}});

    auto r = allocate(func, callerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
}

// -------- Conditional moves --------

static int countCMov(const VFunc& f)
{
    int n = 0;
    for (auto& i : code(f)) n += holds_alternative<CMov>(i);
    return n;
}

// if a == b { 0 -> x; }: the side runs when the jump is not taken.
TEST(select_moves, one_side) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int32, 1});
    func.emit(CmpJmp{"end", "<", 1, 2, VRegType::Int64, false});
    func.emit(BlockEnter{});
    func.emit(MovImm{3, VRegType::Int32, 0});
    func.emit(Mov{0, 3, VRegType::Int32});
    func.emit(BlockLeave{});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Int32}});

    selectMoves(func);

    ASSERT_EQ(func.blocks.size(), 1u);
    const CMov* c = nullptr;
    for (auto& i : code(func)) {
        EXPECT_FALSE(holds_alternative<CmpJmp>(i));
        if (auto* p = get_if<CMov>(&i)) c = p;
    }
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(c->dst, 0);
    EXPECT_EQ(c->src, 3);
    EXPECT_EQ(c->op, ">=");
}

// if a > b { a -> x; } else { b -> x; }: x = b first, then a when a > b.
TEST(select_moves, both_sides) {
    VFunc func;
    func.emit(DeclVar{0, VRegType::Int64});
    func.emit(CmpJmp{"else", ">", 1, 2, VRegType::Int64, true});
    func.emit(Mov{0, 1, VRegType::Int64});
    func.emit(Jmp{"end"});
    func.label("else");
    func.emit(Mov{0, 2, VRegType::Int64});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Int64}});

    selectMoves(func);

    vector<VInstr> c = code(func);
    ASSERT_EQ(func.blocks.size(), 1u);
    ASSERT_EQ(c.size(), 4u);
    auto* m = get_if<Mov>(&c[1]);
    auto* cm = get_if<CMov>(&c[2]);
    ASSERT_TRUE(m && cm);
    EXPECT_EQ(m->src, 2);
    EXPECT_EQ(cm->src, 1);
    EXPECT_EQ(cm->op, ">");
}

TEST(select_moves, join_reached_from_elsewhere) {
    VFunc func;
    func.emit(InitVar{0, VRegType::Int32, 1});
    func.emit(CondJmp{"end", 4, true});
    func.emit(CmpJmp{"end", "==", 1, 2, VRegType::Int64, true});
    func.emit(Mov{0, 1, VRegType::Int32});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Int32}});

    selectMoves(func);

    EXPECT_EQ(countCMov(func), 0);
}

// The other side's move would change what the comparison reads.
TEST(select_moves, both_sides_writing_an_operand) {
    VFunc func;
    func.emit(DeclVar{0, VRegType::Int64});
    func.emit(CmpJmp{"else", ">", 0, 2, VRegType::Int64, true});
    func.emit(Mov{0, 1, VRegType::Int64});
    func.emit(Jmp{"end"});
    func.label("else");
    func.emit(Mov{0, 2, VRegType::Int64});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Int64}});

    selectMoves(func);

    EXPECT_EQ(countCMov(func), 0);
}

// No conditional move for floats on x86.
TEST(select_moves, float_side) {
    VFunc func;
    func.emit(DeclVar{0, VRegType::Float64});
    func.emit(CmpJmp{"end", "<", 1, 2, VRegType::Int64, true});
    func.emit(Mov{0, 1, VRegType::Float64});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Float64}});

    selectMoves(func);

    EXPECT_EQ(countCMov(func), 0);
}

// An inlined `return c;` leaves the block after its jump, reached by nothing.
TEST(select_moves, both_sides_after_inlined_return) {
    VFunc func;
    func.emit(DeclVar{0, VRegType::Int32});
    func.emit(CmpJmp{"else", "<", 1, 2, VRegType::Int32, true});
    func.emit(Mov{0, 1, VRegType::Int32});
    func.emit(Jmp{"end"});
    func.emit(BlockLeave{});
    func.label("else");
    func.emit(Mov{0, 2, VRegType::Int32});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Int32}});

    dropUnreachableBlocks(func);
    selectMoves(func);

    EXPECT_EQ(func.blocks.size(), 1u);
    EXPECT_EQ(countCMov(func), 1);
}

// if a != b { ... } with a, b, c parameters, returning c.
static VFunc oneSide(vector<VInstr> side, VReg ret = 3)
{
    VFunc func;
    func.params = {{1, VRegType::Int32}, {2, VRegType::Int32}, {3, VRegType::Int32}};
    func.emit(CmpJmp{"end", "!=", 1, 2, VRegType::Int32, true});
    func.emit(BlockEnter{});
    for (auto& i : side) func.emit(i);
    func.emit(BlockLeave{});
    func.label("end");
    func.emit(RetPln{{ret}, {VRegType::Int32}});
    selectMoves(func);
    return func;
}

// if a != b { c + 1 -> c; a -> b; }: c + 1 is computed whichever way.
TEST(select_moves, one_side_computing_two) {
    VFunc func = oneSide({MovImm{4, VRegType::Int32, 1}, Add{5, 3, 4, VRegType::Int32},
                          Mov{3, 5, VRegType::Int32}, Mov{2, 1, VRegType::Int32}});

    ASSERT_EQ(func.blocks.size(), 1u);
    vector<const CMov*> cms;
    for (auto& i : func.blocks[0].instrs)
        if (auto* p = get_if<CMov>(&i)) cms.push_back(p);
    ASSERT_EQ(cms.size(), 2u);
    EXPECT_EQ(cms[0]->dst, 3);
    EXPECT_EQ(cms[0]->src, 5);
    EXPECT_EQ(cms[1]->dst, 2);
    EXPECT_EQ(cms[1]->op, "!=");
}

TEST(select_moves, one_side_kept) {
    VRegType t = VRegType::Int32;
    for (auto [side, ret, why] : {
            // b changes before the move into c compares again.
            tuple{vector<VInstr>{Mov{2, 1, t}, MovImm{4, t, 1}, Add{5, 3, 4, t}, Mov{3, 5, t}}, VReg(3), "operand first"},
            tuple{vector<VInstr>{DerefLoad{4, 1, 0, t}, Mov{3, 4, t}}, VReg(3), "reads memory"},
            tuple{vector<VInstr>{Div{4, 3, 1, t}, Mov{3, 4, t}}, VReg(3), "divides"},
            tuple{vector<VInstr>{Add{4, 3, 1, t}, Add{5, 4, 1, t}, Add{6, 5, 1, t}, Add{7, 6, 1, t},
                                 Mov{3, 7, t}}, VReg(3), "too long"},
            tuple{vector<VInstr>{Add{4, 3, 1, t}, Mov{3, 4, t}}, VReg(4), "value read after"}}) {
        EXPECT_EQ(countCMov(oneSide(side, ret)), 0) << why;
    }
}

// if a > b { x - 1 -> x; } else { a -> x; }: x would be a's already.
TEST(select_moves, both_sides_reading_the_variable) {
    VFunc func;
    func.params = {{0, VRegType::Int64}, {1, VRegType::Int64}, {2, VRegType::Int64}};
    func.emit(CmpJmp{"else", ">", 1, 2, VRegType::Int64, true});
    func.emit(MovImm{3, VRegType::Int64, 1});
    func.emit(Sub{4, 0, 3, VRegType::Int64});
    func.emit(Mov{0, 4, VRegType::Int64});
    func.emit(Jmp{"end"});
    func.label("else");
    func.emit(Mov{0, 1, VRegType::Int64});
    func.label("end");
    func.emit(RetPln{{0}, {VRegType::Int64}});

    selectMoves(func);

    EXPECT_EQ(countCMov(func), 0);
}

// -------- Narrow comparisons --------

static const Cmp* onlyCmp(const VFunc& f)
{
    for (auto& b : f.blocks)
        for (auto& i : b.instrs)
            if (auto* c = get_if<Cmp>(&i)) return c;
    return nullptr;
}

// i <= 16000 with int32 i, widened to int64 by palan-sa: compared at 32 bits.
TEST(narrow_compares, widened_against_constant) {
    for (auto [from, to, value, narrowed] : {
            tuple{VRegType::Int32, VRegType::Int64, 16000LL, true},
            tuple{VRegType::Uint32, VRegType::Int64, 16000LL, true},
            tuple{VRegType::Int32, VRegType::Int64, 1LL << 40, false},   // the narrow type does not hold it
            tuple{VRegType::Int32, VRegType::Uint64, 16000LL, false}}) { // negatives would order after it
        VFunc func;
        func.params = {{0, from}};
        func.emit(Convert{1, 0, from, to});
        func.emit(MovImm{2, to, value});
        func.emit(Cmp{3, "<=", 1, 2, to});
        func.emit(RetPln{{3}, {VRegType::Uint8}});

        narrowCompares(func);

        const Cmp* c = onlyCmp(func);
        ASSERT_NE(c, nullptr);
        EXPECT_EQ(c->type, narrowed ? from : to) << value;
        EXPECT_EQ(c->lhs, narrowed ? 0 : 1) << value;
    }
}

// -------- A value moved into a variable --------

// i + 1 -> i: the sum takes i's register, so the move goes away.
TEST(regalloc, moved_value_takes_variable_register) {
    for (bool readBetween : {false, true}) {
        VFunc func;
        func.emit(InitVar{0, VRegType::Int64, 0});
        func.label("top");
        func.emit(Add{1, 0, 0, VRegType::Int64});
        if (readBetween) func.emit(DerefStore{9, 0, 0, VRegType::Int64});
        func.emit(Mov{0, 1, VRegType::Int64});
        func.emit(DerefStore{9, 8, 0, VRegType::Int64});
        func.emit(Jmp{"top"});

        auto r = allocate(func, x86Target);

        ASSERT_FALSE(r.regMap.at(0).isStack());
        EXPECT_EQ(r.regMap.at(1).reg == r.regMap.at(0).reg, !readBetween) << readBetween;
    }
}

// -------- Common computations --------

static int countOf(const VFunc& f, size_t kind)
{
    int n = 0;
    for (auto& b : f.blocks)
        for (auto& i : b.instrs) n += i.index() == kind;
    return n;
}

// a + b and b + a in one block are one sum, unless a changes between them.
TEST(common_exprs, block_repeats_a_sum) {
    for (bool written : {false, true}) {
        VFunc func;
        func.params = {{0, VRegType::Int64}, {1, VRegType::Int64}};
        func.emit(Add{2, 0, 1, VRegType::Int64});
        if (written) func.emit(Mov{0, 2, VRegType::Int64});
        func.emit(Add{3, 1, 0, VRegType::Int64});
        func.emit(Mul{4, 2, 3, VRegType::Int64});
        func.emit(RetPln{{4}, {VRegType::Int64}});

        eliminateCommonExprs(func);

        EXPECT_EQ(countOf(func, VInstr(Add{}).index()), written ? 2 : 1) << written;
        const Mul* m = nullptr;
        for (auto& i : func.blocks[0].instrs) if (auto* x = get_if<Mul>(&i)) m = x;
        ASSERT_NE(m, nullptr);
        EXPECT_EQ(m->lhs == m->rhs, !written) << written;
    }
}

// while a * a < b { a * a + b -> a; }: the body, reached only from the test, takes
// the test's product. Not when a changes before, nor where another way leads in,
// and an integer's widening is done again.
TEST(common_exprs, block_after_the_test) {
    const VRegType F = VRegType::Float64, I32 = VRegType::Int32, I64 = VRegType::Int64;
    enum Case { alone, written, joined };
    for (Case c : {alone, written, joined}) {
        VFunc func;
        func.params = {{0, F}, {1, F}, {7, I32}};
        func.emit(CondJmp{c == joined ? "body" : "test", 7, true});
        func.emit(Jmp{"test"});
        func.label("body");
        if (c == written) func.emit(Mov{0, 1, F});
        func.emit(Mul{2, 0, 0, F});
        func.emit(Convert{5, 7, I32, I64});
        func.emit(DerefStore{5, 0, 2, F});
        func.emit(Add{3, 2, 1, F});
        func.emit(Mov{0, 3, F});
        func.label("test");
        func.emit(Convert{6, 7, I32, I64});
        func.emit(DerefStore{6, 0, 1, F});
        func.emit(Mul{4, 0, 0, F});
        func.emit(CmpJmp{"body", "<", 4, 1, F, false});
        func.label("end");
        func.emit(RetPln{{0}, {F}});

        eliminateCommonExprs(func);

        EXPECT_EQ(countOf(func, VInstr(Mul{}).index()), c == alone ? 1 : 2) << c;
        EXPECT_EQ(countOf(func, VInstr(Convert{}).index()), 2) << c;
        for (auto& i : code(func))
            if (auto* a = get_if<Add>(&i)) EXPECT_EQ(a->lhs, c == alone ? 4 : 2) << c;
    }
}

// -------- Indexes at least 0 --------

// t = 0, then t + 1: a[t] reads t itself, unwidened. Not when t starts
// negative, is a parameter, or changes between its widening and the access.
TEST(nonneg_indexes, int32_counter_is_the_index) {
    enum Case { counter, negative, param, changed };
    for (Case c : {counter, negative, param, changed}) {
        VFunc func;
        func.params = {{0, VRegType::Ptr64}};
        if (c == param) func.params.push_back({1, VRegType::Int32});
        else func.emit(InitVar{1, VRegType::Int32, c == negative ? -1 : 0});
        func.emit(MovImm{2, VRegType::Int32, 1});
        func.emit(Convert{3, 1, VRegType::Int32, VRegType::Int64});
        func.emit(Add{5, 1, 2, VRegType::Int32});
        if (c == changed) func.emit(Mov{1, 5, VRegType::Int32});
        func.emit(DerefLoadIdx{4, 0, 3, 4, 0, VRegType::Uint32});
        if (c != changed) func.emit(Mov{1, 5, VRegType::Int32});
        func.emit(RetPln{{4}, {VRegType::Uint32}});

        useNonNegIndexes(func);

        bool used = c == counter;
        EXPECT_EQ(countOf(func, VInstr(Convert{}).index()), used ? 0 : 1) << c;
        const DerefLoadIdx* l = nullptr;
        for (auto& i : func.blocks[0].instrs) if (auto* x = get_if<DerefLoadIdx>(&i)) l = x;
        ASSERT_NE(l, nullptr);
        EXPECT_EQ(l->idx, used ? 1 : 3) << c;
    }
}

// A widening read also as a value stays for that read.
TEST(nonneg_indexes, widening_read_otherwise_stays) {
    VFunc func;
    func.params = {{0, VRegType::Ptr64}};
    func.emit(InitVar{1, VRegType::Int32, 3});
    func.emit(Convert{2, 1, VRegType::Int32, VRegType::Int64});
    func.emit(DerefLoadIdx{3, 0, 2, 8, 0, VRegType::Int64});
    func.emit(Add{4, 3, 2, VRegType::Int64});
    func.emit(RetPln{{4}, {VRegType::Int64}});

    useNonNegIndexes(func);

    EXPECT_EQ(countOf(func, VInstr(Convert{}).index()), 1);
    EXPECT_EQ(get<DerefLoadIdx>(func.blocks[0].instrs[2]).idx, 1);
}

// k << 9 in a loop over j goes before the loop; j << 9 and k / j stay.
TEST(hoist_invariants, loop_does_not_change_operand) {
    VFunc func;
    func.params = {{0, VRegType::Int64}, {1, VRegType::Int64}};  // k, a pointer
    func.emit(InitVar{2, VRegType::Int64, 0});                   // j
    func.emit(Jmp{"start"});
    func.label("body");
    func.emit(ShiftImm{3, 0, 9, ShiftOp::Shl, VRegType::Int64});
    func.emit(ShiftImm{4, 2, 9, ShiftOp::Shl, VRegType::Int64});
    func.emit(Div{5, 0, 2, VRegType::Int64});
    func.emit(Add{6, 3, 4, VRegType::Int64});
    func.emit(Add{7, 6, 5, VRegType::Int64});
    func.emit(DerefStore{1, 0, 7, VRegType::Int64});
    func.emit(MovImm{8, VRegType::Int64, 1});
    func.emit(Add{9, 2, 8, VRegType::Int64});
    func.emit(Mov{2, 9, VRegType::Int64});
    func.label("start");
    func.emit(MovImm{10, VRegType::Int64, 512});
    func.emit(CmpJmp{"body", "<", 2, 10, VRegType::Int64, false});
    func.emit(RetPln{{}, {}});

    hoistInvariants(func);

    // The constants go too.
    auto& pre = func.blocks[0].instrs;
    ASSERT_EQ(pre.size(), 5u);
    auto* s = get_if<ShiftImm>(&pre[1]);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(s->src, 0);
    EXPECT_TRUE(holds_alternative<MovImm>(pre[2]));
    EXPECT_TRUE(holds_alternative<MovImm>(pre[3]));
    EXPECT_TRUE(holds_alternative<Jmp>(pre[4]));
    EXPECT_EQ(countOf(func, VInstr(ShiftImm{}).index()), 2);
    EXPECT_EQ(countOf(func, VInstr(Div{}).index()), 1);
}

// -------- Constants --------

// rotr32(x, 6) expanded: 32 - n is 26, and both shifts are by an immediate.
TEST(fold_constants, expanded_rotate) {
    VFunc func;
    func.params = {{0, VRegType::Uint32}};
    func.emit(MovImm{1, VRegType::Int32, 6});
    func.emit(Copy{2, 1, VRegType::Int32});           // the parameter n
    func.emit(MovImm{3, VRegType::Int32, 32});
    func.emit(Sub{4, 3, 2, VRegType::Int32});
    func.emit(Convert{5, 2, VRegType::Int32, VRegType::Uint32});
    func.emit(Convert{6, 4, VRegType::Int32, VRegType::Uint32});
    func.emit(Shift{7, 0, 5, ShiftOp::Shr, VRegType::Uint32});
    func.emit(Shift{8, 0, 6, ShiftOp::Shl, VRegType::Uint32});
    func.emit(BitOr{9, 7, 8, VRegType::Uint32});
    func.emit(RetPln{{9}, {VRegType::Uint32}});

    foldConstants(func);

    auto& c = func.blocks[0].instrs;
    auto* r = get_if<ShiftImm>(&c[6]);
    auto* l = get_if<ShiftImm>(&c[7]);
    ASSERT_NE(r, nullptr);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(r->count, 6);
    EXPECT_EQ(l->count, 26);
}

// Constants wrap to their type, and a value assigned again is not one.
TEST(fold_constants, wraps_and_skips_variables) {
    VFunc func;
    func.emit(MovImm{0, VRegType::Uint8, 200});
    func.emit(MovImm{1, VRegType::Uint8, 100});
    func.emit(Add{2, 0, 1, VRegType::Uint8});
    func.emit(Convert{3, 2, VRegType::Uint8, VRegType::Int8});
    func.emit(Neg{4, 3, VRegType::Int8});
    func.emit(Convert{5, 4, VRegType::Int8, VRegType::Int64});
    func.emit(InitVar{6, VRegType::Int64, 1});
    func.emit(Mov{6, 5, VRegType::Int64});
    func.emit(Add{7, 6, 5, VRegType::Int64});
    func.emit(RetPln{{7}, {VRegType::Int64}});

    foldConstants(func);

    auto& c = func.blocks[0].instrs;
    auto* sum = get_if<MovImm>(&c[2]);
    auto* wide = get_if<MovImm>(&c[5]);
    ASSERT_NE(sum, nullptr);
    ASSERT_NE(wide, nullptr);
    EXPECT_EQ(sum->value, 44);
    EXPECT_EQ(wide->value, -44);
    EXPECT_TRUE(holds_alternative<Add>(c[8]));
}

// -------- The frame after a quick exit --------

// if n < 2 { return n; } f(n - 1): the rest reads n from a copy made where it starts.
TEST(defer_frame, entry_branches_to_return) {
    for (bool exitCalls : {false, true}) {
        VFunc func;
        func.params = {{0, VRegType::Int64}};
        func.emit(MovImm{1, VRegType::Int64, 2});
        func.emit(CmpJmp{"rest", "<", 0, 1, VRegType::Int64, true});
        if (exitCalls) func.emit(CallPln{"g", {}, {}, {}});
        func.emit(RetPln{{0}, {VRegType::Int64}});
        func.label("rest");
        func.emit(CallPln{"f", {0}, {2}, {VRegType::Int64}});
        func.emit(RetPln{{2}, {VRegType::Int64}});

        deferFrame(func);

        if (exitCalls) {
            EXPECT_EQ(func.framedFrom, -1);
            continue;
        }
        EXPECT_EQ(func.quickExit, 1);
        ASSERT_EQ(func.framedFrom, 2);
        auto& rest = func.blocks[2].instrs;
        auto* c = get_if<Copy>(&rest[0]);
        ASSERT_NE(c, nullptr);
        EXPECT_EQ(c->src, 0);
        EXPECT_EQ(get<CallPln>(rest[1]).args[0], c->dst);
        EXPECT_EQ(get<RetPln>(func.blocks[1].instrs[0]).rets[0], 0);
    }
}

// for a pack of 0 up to 1: search its mask, count 4 and place 7; one found returns.
static VFunc packLoop(int filler = 0)
{
    const VRegType i64 = VRegType::Int64;
    VFunc func;
    func.name = "f";
    func.params = {{0, VRegType::Ptr64}, {1, i64}};
    func.emit(InitVar{2, i64, 0});
    func.emit(Jmp{"start"});
    func.label("body");
    func.emit(Sub{4, 1, 2, i64});
    func.emit(MovImm{5, i64, 16});
    func.emit(Cmp{6, ">", 4, 5, i64});
    func.emit(CondJmp{"counted", 6, true});
    func.emit(MovImm{12, i64, 16});
    func.emit(Mov{4, 12, i64});
    func.label("counted");
    func.emit(PackLoad{8, 0, 2, 4});
    func.emit(PackCmpImm{9, 8, 13, PackCmpOp::Eq});
    func.emit(FindFirst{7, 9, 4});
    for (int k = 0; k < filler; k++) func.emit(DerefStore{0, k, 2, i64});
    func.emit(Cmp{10, "<", 7, 4, i64});
    func.emit(CondJmp{"none", 10, true});
    func.emit(RetPln{{7}, {i64}});
    func.label("none");
    func.emit(MovImm{11, i64, 16});
    func.emit(Add{13, 2, 11, i64});
    func.emit(Mov{2, 13, i64});
    func.label("start");
    func.emit(Cmp{3, "<", 2, 1, i64});
    func.emit(CondJmp{"body", 3, false});
    func.emit(RetPln{{1}, {i64}});
    return func;
}

static vector<PackLoad> packLoads(const VFunc& func)
{
    vector<PackLoad> loads;
    for (auto& b : func.blocks)
        for (auto& i : b.instrs)
            if (auto* p = get_if<PackLoad>(&i)) loads.push_back(*p);
    return loads;
}

// The whole packs' copy comes first and has no count; the loop as it was follows.
TEST(split_packs, whole_then_rest) {
    VFunc func = packLoop();
    splitPackLoops(func);
    vector<PackLoad> loads = packLoads(func);
    ASSERT_EQ(loads.size(), 2u);
    EXPECT_EQ(loads[0].len, -1);
    EXPECT_EQ(loads[1].len, 4);
    // The index is the loops' own, handed on from one to the other.
    EXPECT_EQ(loads[0].idx, loads[1].idx);
    EXPECT_NE(loads[0].dst, loads[1].dst);

    foldConstants(func);
    int branches = 0;
    for (auto& b : func.blocks)
        for (auto& i : b.instrs) branches += holds_alternative<CondJmp>(i);
    EXPECT_EQ(branches, 5);  // the copy lost the one that limits the count
}

// Of 4-byte elements a whole pack has 4, which replace all of the variable's.
TEST(split_packs, whole_replaces_all) {
    VFunc func = packLoop();
    for (auto& b : func.blocks)
        for (size_t k = 0; k < b.instrs.size(); k++)
            if (auto* p = get_if<PackLoad>(&b.instrs[k])) {
                p->size = 4;
                b.instrs.insert(b.instrs.begin() + k + 1, PackKeep{14, 8, 13, 4, 4});
            }
    splitPackLoops(func);
    vector<PackLoad> loads = packLoads(func);
    ASSERT_EQ(loads.size(), 2u);
    vector<long long> counts;
    int kept = 0, copied = 0;
    for (auto& b : func.blocks)
        for (auto& i : b.instrs) {
            if (auto* m = get_if<MovImm>(&i); m && b.label == "start_split") counts.push_back(m->value);
            if (auto* k = get_if<PackKeep>(&i)) { kept++; EXPECT_EQ(k->len, 4); }
            if (auto* c = get_if<Copy>(&i)) { copied++; EXPECT_EQ(c->src, loads[0].dst); }
        }
    EXPECT_EQ(counts, vector<long long>{4});
    EXPECT_EQ(kept, 1);
    EXPECT_EQ(copied, 1);
}

// A loop that only writes has no load to be found by.
TEST(split_packs, only_stored) {
    VFunc func = packLoop();
    for (auto& b : func.blocks)
        for (auto& i : b.instrs)
            if (auto* p = get_if<PackLoad>(&i)) i = PackStore{p->base, p->idx, 9, p->len, 1};
    splitPackLoops(func);
    vector<VReg> lens;
    for (auto& b : func.blocks)
        for (auto& i : b.instrs)
            if (auto* p = get_if<PackStore>(&i)) lens.push_back(p->len);
    EXPECT_EQ(lens, (vector<VReg>{-1, 4}));
}

TEST(split_packs, large_body_kept) {
    VFunc func = packLoop(100);
    splitPackLoops(func);
    EXPECT_EQ(packLoads(func).size(), 1u);
}

// A loop of another shape is left as it is.
TEST(split_packs, other_shapes_kept) {
    VFunc entered = packLoop();
    entered.blocks[0].instrs.pop_back();  // starts with the body, not the test
    splitPackLoops(entered);
    EXPECT_EQ(packLoads(entered).size(), 1u);

    VFunc counted = packLoop();
    get<RetPln>(counted.blocks.back().instrs.back()).rets = {4};  // the count is read after the loop
    splitPackLoops(counted);
    EXPECT_EQ(packLoads(counted).size(), 1u);

    VFunc tested = packLoop();
    auto& last = tested.blocks[tested.blocks.size() - 2].instrs;
    get<Cmp>(last[0]).op = "!=";
    splitPackLoops(tested);
    EXPECT_EQ(packLoads(tested).size(), 1u);
}

// for i from 0 below times: s[i] -> s[i + 8], entered at the test.
static VFunc shortLoop(int times, int filler = 0)
{
    const VRegType i64 = VRegType::Int64;
    VFunc func;
    func.name = "f";
    func.params = {{0, VRegType::Ptr64}};
    func.emit(InitVar{1, i64, 0});
    func.emit(Jmp{"start"});
    func.label("body");
    func.emit(DerefLoadIdx{2, 0, 1, 1, 0, VRegType::Uint8});
    func.emit(DerefStoreIdx{0, 1, 1, 8, 2, VRegType::Uint8});
    for (int k = 0; k < filler; k++) func.emit(DerefStore{0, 100 + k, 2, VRegType::Uint8});
    func.emit(MovImm{3, i64, 1});
    func.emit(Add{4, 1, 3, i64});
    func.emit(Mov{1, 4, i64});
    func.label("start");
    func.emit(MovImm{5, i64, times});
    func.emit(Cmp{6, "<", 1, 5, i64});
    func.emit(CondJmp{"body", 6, false});
    func.emit(RetPln{{}, {}});
    return func;
}

TEST(unroll_loops, copy_for_each) {
    VFunc func = shortLoop(8);
    EXPECT_TRUE(unrollLoops(func));
    foldConstants(func);
    ASSERT_EQ(func.blocks.size(), 1u);
    vector<int> from, to;
    for (auto& i : func.blocks[0].instrs) {
        if (auto* l = get_if<DerefLoad>(&i)) from.push_back(l->offset);
        if (auto* s = get_if<DerefStore>(&i)) to.push_back(s->offset);
    }
    EXPECT_EQ(from, (vector<int>{0, 1, 2, 3, 4, 5, 6, 7}));
    EXPECT_EQ(to, (vector<int>{8, 9, 10, 11, 12, 13, 14, 15}));
}

TEST(unroll_loops, others_kept) {
    for (int times : {0, 9}) {
        VFunc func = shortLoop(times);
        EXPECT_FALSE(unrollLoops(func)) << times;
    }
    VFunc large = shortLoop(8, 20);
    EXPECT_FALSE(unrollLoops(large));

    VFunc readAfter = shortLoop(3);
    get<RetPln>(readAfter.blocks.back().instrs.back()) = {{1}, {VRegType::Int64}};
    EXPECT_FALSE(unrollLoops(readAfter));

    VFunc calls = shortLoop(3);
    calls.blocks[1].instrs.insert(calls.blocks[1].instrs.begin(), CallPln{"g", {}, {}, {}});
    EXPECT_FALSE(unrollLoops(calls));

    VFunc unknown = shortLoop(3);
    unknown.params.push_back({7, VRegType::Int64});
    unknown.blocks[0].instrs[0] = Copy{1, 7, VRegType::Int64};
    EXPECT_FALSE(unrollLoops(unknown));

    // Its address is taken: a store through it may change the count.
    VFunc taken = shortLoop(3);
    taken.blocks[0].instrs.insert(taken.blocks[0].instrs.begin() + 1, LeaLocal{8, 1});
    EXPECT_FALSE(unrollLoops(taken));
}

// 9 is the mask of a whole pack; its search moves to where one was found.
static VFunc maskSearch(VReg after)
{
    const VRegType i64 = VRegType::Int64;
    VFunc func;
    func.params = {{0, VRegType::Ptr64}, {1, i64}};
    func.emit(PackLoad{8, 0, 1, -1});
    func.emit(PackCmpImm{9, 8, 13, PackCmpOp::Eq});
    func.emit(FindFirst{7, 9, -1});
    func.emit(MovImm{2, i64, 16});
    func.emit(CmpJmp{"none", "<", 7, 2, i64, true});
    func.emit(RetPln{{7}, {i64}});
    func.label("none");
    func.emit(RetPln{{after}, {i64}});
    return func;
}

// The opposite of a mask, on either side of the '&&', is left out of it. One
// read elsewhere too, or of a mask changed since, stays.
TEST(fuse_mask_nots, either_side) {
    enum { LEFT, RIGHT, BOTH, READ, CHANGED };
    for (int form : {LEFT, RIGHT, BOTH, READ, CHANGED}) {
        const VRegType M = VRegType::Vec128;
        VFunc func;
        func.emit(PackCmp{0, 8, 9, PackCmpOp::Eq});
        func.emit(PackCmp{1, 7, 9, PackCmpOp::Eq});
        func.emit(BitNot{2, 0, M});
        if (form == BOTH) func.emit(BitNot{4, 1, M});
        if (form == CHANGED) func.emit(Mov{0, 1, M});
        int other = form == BOTH ? 4 : 1;
        func.emit(form == RIGHT ? BitAnd{3, other, 2, M} : BitAnd{3, 2, other, M});
        func.emit(MaskBits{5, 3, -1});
        if (form == READ) func.emit(MaskBits{6, 2, -1});
        func.linkBlocks();

        fuseMaskNots(func);

        auto& in = func.blocks[0].instrs;
        auto at = find_if(in.begin(), in.end(), [](auto& i) { return holds_alternative<PackAndNot>(i); });
        ASSERT_EQ(at != in.end(), form != READ && form != CHANGED) << form;
        if (at == in.end()) continue;
        EXPECT_EQ(get<PackAndNot>(*at).lhs, 0) << form;
        EXPECT_EQ(get<PackAndNot>(*at).rhs, other) << form;
        EXPECT_EQ(count_if(in.begin(), in.end(), [](auto& i) { return holds_alternative<BitNot>(i); }), form == BOTH) << form;
    }
}

TEST(defer_mask_search, only_where_found) {
    VFunc func = maskSearch(1);
    deferMaskSearch(func);
    ASSERT_TRUE(holds_alternative<MaskJmp>(func.blocks[0].instrs.back()));
    EXPECT_EQ(func.blocks[0].instrs.size(), 4u);
    EXPECT_TRUE(holds_alternative<FindFirst>(func.blocks[1].instrs.front()));
}

TEST(defer_mask_search, kept_when_read_otherwise) {
    VFunc func = maskSearch(7);
    deferMaskSearch(func);
    EXPECT_TRUE(holds_alternative<CmpJmp>(func.blocks[0].instrs.back()));
}

TEST(transform, comparisons_folded) {
    for (auto [op, small, equal] : {tuple{"<", 1, 0}, tuple{"<=", 1, 1}, tuple{">", 0, 0},
                                    tuple{">=", 0, 1}, tuple{"==", 0, 1}, tuple{"!=", 1, 0}}) {
        VFunc func;
        func.emit(MovImm{0, VRegType::Int64, -1});
        func.emit(MovImm{1, VRegType::Int64, 16});
        func.emit(Cmp{2, op, 0, 1, VRegType::Int64});
        func.emit(Cmp{3, op, 1, 1, VRegType::Int64});
        func.emit(RetPln{{2, 3}, {VRegType::Uint8, VRegType::Uint8}});
        foldConstants(func);
        ASSERT_TRUE(holds_alternative<MovImm>(func.blocks[0].instrs[2])) << op;
        EXPECT_EQ(get<MovImm>(func.blocks[0].instrs[2]).value, small) << op;
        EXPECT_EQ(get<MovImm>(func.blocks[0].instrs[3]).value, equal) << op;
    }
}

// pos (0) goes to an expanded call as its parameter (2), and the call's
// result (3) comes back to it; 1 is a value read on.
static VFunc expandedCall(bool posReadAfter)
{
    const VRegType i64 = VRegType::Int64;
    VFunc func;
    func.params = {{0, i64}, {1, i64}};
    func.emit(DeclVar{3, i64});
    func.emit(Copy{2, 0, i64});
    func.emit(CmpJmp{"else", "<", 2, 1, i64, true});
    func.emit(Add{4, 2, 1, i64});
    func.emit(Mov{2, 4, i64});
    func.emit(Mov{3, 2, i64});
    func.emit(Jmp{"end"});
    func.label("else");
    func.emit(MovImm{5, i64, -1});
    func.emit(Mov{3, 5, i64});
    func.label("end");
    if (posReadAfter) func.emit(Sub{6, 0, 3, i64});
    func.emit(Mov{0, 3, i64});
    func.emit(RetPln{{posReadAfter ? 6 : 0}, {i64}});
    return func;
}

static int countMoves(const VFunc& func)
{
    int n = 0;
    for (auto& b : func.blocks)
        for (auto& i : b.instrs) n += holds_alternative<Copy>(i) || holds_alternative<Mov>(i) || holds_alternative<DeclVar>(i);
    return n;
}

TEST(merge_copies, parameter_and_result_of_expanded_call) {
    VFunc func = expandedCall(false);
    mergeCopies(func, x86Target);
    // The sum and the constant are moved to pos, nothing else.
    EXPECT_EQ(countMoves(func), 2);
    for (auto& b : func.blocks)
        for (auto& i : b.instrs)
            if (auto* m = get_if<Mov>(&i)) EXPECT_EQ(m->dst, 0);
}

// pos keeps its value over the call, so the parameter the callee changes is another variable.
TEST(merge_copies, kept_apart_when_read_later) {
    VFunc func = expandedCall(true);
    mergeCopies(func, x86Target);
    bool copied = false;
    for (auto& i : func.blocks[0].instrs)
        if (auto* c = get_if<Copy>(&i)) copied = c->src == 0 && c->dst != 0;
    EXPECT_TRUE(copied);
}

// The seventh parameter is on the caller's stack; what is copied from it may take a register.
TEST(merge_copies, stack_parameter_kept) {
    const VRegType i64 = VRegType::Int64;
    VFunc func;
    for (VReg v = 0; v < 7; v++) func.params.push_back({v, i64});
    func.emit(Copy{7, 6, i64});
    func.emit(Copy{8, 5, i64});
    func.emit(Add{9, 7, 8, i64});
    func.emit(RetPln{{9}, {i64}});
    mergeCopies(func, x86Target);
    EXPECT_EQ(countMoves(func), 1);
}

// The end of an expanded call that returned a constant, tested by its caller.
static VFunc testedResult(long long returned, VReg readLater)
{
    const VRegType i64 = VRegType::Int64;
    VFunc func;
    func.params = {{0, i64}, {1, i64}};
    func.emit(CmpJmp{"other", "<", 0, 1, i64, true});
    func.emit(MovImm{2, i64, returned});
    func.emit(Mov{3, 2, i64});
    func.emit(Jmp{"end"});
    func.label("other");
    func.emit(Mov{3, 1, i64});
    func.label("end");
    func.emit(Copy{4, 3, i64});
    func.emit(Mov{0, 4, i64});
    func.emit(MovImm{5, i64, 0});
    func.emit(Cmp{6, "<", 0, 5, i64});
    func.emit(CondJmp{"good", 6, true});
    func.emit(RetPln{{1}, {i64}});
    func.label("good");
    func.emit(RetPln{{readLater}, {i64}});
    return func;
}

// The way with the constant updates pos and goes where the test leads.
TEST(thread_jumps, returned_constant_tested) {
    for (long long returned : {-1, 5}) {
        VFunc func = testedResult(returned, 0);
        threadJumps(func);
        auto& in = func.blocks[1].instrs;
        ASSERT_TRUE(holds_alternative<Jmp>(in.back()));
        string to = get<Jmp>(in.back()).label;
        if (returned < 0) EXPECT_NE(to, "good");
        else EXPECT_EQ(to, "good");
        EXPECT_NE(to, "end");
        ASSERT_TRUE(holds_alternative<Mov>(in[in.size() - 2]));
        EXPECT_EQ(get<Mov>(in[in.size() - 2]).dst, 0);
        EXPECT_EQ(get<Mov>(in[in.size() - 2]).src, 3);
    }
}

// What the skipped block computes is read after it.
TEST(thread_jumps, value_read_later_kept) {
    VFunc func = testedResult(-1, 4);
    threadJumps(func);
    EXPECT_EQ(get<Jmp>(func.blocks[1].instrs.back()).label, "end");
}

// `if f(c)`, where f returns c == 13 || c == 10 through a variable.
TEST(thread_jumps, bool_result_branches) {
    const VRegType i64 = VRegType::Int64, u8 = VRegType::Uint8;
    VFunc func;
    func.params = {{0, i64}};
    func.emit(InitVar{1, u8, 0});
    func.emit(MovImm{2, i64, 13});
    func.emit(Cmp{3, "==", 0, 2, i64});
    func.emit(CondJmp{"yes", 3, false});
    func.emit(MovImm{4, i64, 10});
    func.emit(Cmp{5, "==", 0, 4, i64});
    func.emit(CondJmp{"end", 5, true});
    func.label("yes");
    func.emit(MovImm{6, u8, 1});
    func.emit(Mov{1, 6, u8});
    func.label("end");
    func.emit(Copy{7, 1, u8});
    func.emit(CondJmp{"no", 7, true});
    func.emit(RetPln{{2}, {i64}});
    func.label("no");
    func.emit(RetPln{{4}, {i64}});
    threadJumps(func);
    for (auto& b : func.blocks) {
        EXPECT_NE(b.label, "end");
        for (auto& i : b.instrs) EXPECT_FALSE(holds_alternative<Copy>(i));
    }
}
