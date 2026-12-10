/// codegen unit tests
///
/// @file basicTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include "PlnRegAlloc.h"
#include "PlnX86Internal.h"

// Minimal target used across tests: 2 int-arg regs, 1 callee-saved reg.
static const PlnTarget testPhys = {
    { X86Reg::RDI, X86Reg::RSI },  // intArgs
    {},                            // floatArgs
    X86Reg::RAX,                   // intRet
    { X86Reg::RBX },               // calleeSaved
    {}, {}, {}, x86Clobbers
};

// -------- Stack slot sizing --------

// int64 variable → 8-byte slot at -8(%rbp), frameSize 16
TEST(regalloc, stack_int64) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int64, 0});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -8);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Int64);
    EXPECT_EQ(r.frameSize, 16);
}

// int32 variable → 4-byte slot at -4(%rbp), frameSize 16
TEST(regalloc, stack_int32) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int32, 0});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -4);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Int32);
    EXPECT_EQ(r.frameSize, 16);
}

// int32 then int64 → int64 aligned to 8-byte boundary; padding between them
TEST(regalloc, stack_mixed_alignment) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int32, 0});  // offset -4
    func.instrs.push_back(InitVar{1, VRegType::Int64, 0});  // alignUp(4,8)=8, offset -16

    auto r = allocateRegisters(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).stackOffset, -4);
    EXPECT_EQ(r.regMap.at(1).stackOffset, -16);
    EXPECT_EQ(r.frameSize, 16);
}

// Two int64 variables → frameSize stays a multiple of 16
TEST(regalloc, stack_frame_alignment) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int64, 0});  // offset -8
    func.instrs.push_back(InitVar{1, VRegType::Int64, 0});  // offset -16

    auto r = allocateRegisters(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).stackOffset, -8);
    EXPECT_EQ(r.regMap.at(1).stackOffset, -16);
    EXPECT_EQ(r.frameSize, 16);
}

// -------- Register assignment --------

// Value used only as arg to a single call → assigned to that arg register
TEST(regalloc, arg_register) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Int64, 42});
    func.instrs.push_back(CallC{"foo", {0}, {}, {}});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.frameSize, 0);
}

// Value used as arg by two calls → needs callee-saved register
TEST(regalloc, callee_saved_two_call_uses) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Ptr64, 0});  // r0 = label
    func.instrs.push_back(CallC{"puts", {0}, {}, {}});            // first use
    func.instrs.push_back(CallC{"puts", {0}, {}, {}});            // second use → callee-saved

    auto r = allocateRegisters(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
}

// -------- Bug-prone cases --------

// Dead vreg (defined but never used) → not allocated; absent from RegMap
TEST(regalloc, dead_vreg_not_allocated) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Int64, 42});  // never used

    auto r = allocateRegisters(func, testPhys);

    EXPECT_EQ(r.regMap.count(0), 0u);
    EXPECT_EQ(r.frameSize, 0);
}

// callee-saved registers exhausted → second vreg spills to stack with correct type size
TEST(regalloc, callee_saved_spill_to_stack) {
    // testPhys has only 1 callee-saved (%rbx); second vreg needing callee-saved spills.
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Ptr64, 0});   // r0 def at 0
    func.instrs.push_back(MovImm{1, VRegType::Int32, 42});  // r1 def at 1
    func.instrs.push_back(CallC{"foo", {}, {}, {}});                 // idx 2: intervening call
    func.instrs.push_back(CallC{"bar", {0}, {}, {}});                // r0 used at 3 → callee-saved → %rbx
    func.instrs.push_back(CallC{"baz", {1}, {}, {}});                // r1 used at 4 → spills (Int32 stack)

    auto r = allocateRegisters(func, testPhys);

    // r0 (live first, same access count) keeps the only callee-saved register
    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    // r1 spills; must use 4-byte slot (Int32), not 8-byte
    ASSERT_TRUE(r.regMap.at(1).isStack());
    EXPECT_EQ(r.regMap.at(1).stackOffset, -12);  // below the %rbx save slot
    EXPECT_EQ(r.regMap.at(1).type, VRegType::Int32);
    EXPECT_EQ(r.frameSize, 16);
}

// -------- Caller-saved registers for values nothing clobbers --------

static const PlnTarget callerPhys = {
    { X86Reg::RDI, X86Reg::RSI }, {}, X86Reg::RAX, { X86Reg::RBX }, {}, {}, {}, x86Clobbers, { X86Reg::RDI, X86Reg::RSI }
};

// A temporary in a function without calls takes a caller-saved register,
// leaving nothing to save and restore.
TEST(regalloc, temp_without_call_caller_saved) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Int64, 1});
    func.instrs.push_back(Add{1, 0, 0, VRegType::Int64});
    func.instrs.push_back(DerefStore{1, 0, 1, VRegType::Int64});

    auto r = allocateRegisters(func, callerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RSI);
    EXPECT_TRUE(r.usedCalleeSaved.empty());
}

// A value living across a call, or read by one, needs a register the call keeps.
TEST(regalloc, call_clobbered_value_callee_saved) {
    for (bool across : {false, true}) {
        VFunc func;
        func.instrs.push_back(MovImm{0, VRegType::Ptr64, 0});
        func.instrs.push_back(CallC{"f", {0}, {}, {}});
        func.instrs.push_back(CallC{"g", {0}, {}, {}});
        if (across) func.instrs.push_back(DerefLoad{1, 0, 0, VRegType::Int64});

        auto r = allocateRegisters(func, callerPhys);

        EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX) << across;
    }
}

// A parameter kept in its argument register holds it for its live range.
TEST(regalloc, caller_saved_not_over_param) {
    VFunc func;
    func.params = {{0, VRegType::Int64}};
    func.instrs.push_back(MovImm{1, VRegType::Int64, 1});
    func.instrs.push_back(Add{2, 1, 1, VRegType::Int64});
    func.instrs.push_back(DerefStore{0, 0, 2, VRegType::Int64});

    auto r = allocateRegisters(func, callerPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RDI);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RSI);
    EXPECT_NE(r.regMap.at(2).reg, X86Reg::RDI);
}

// A callee-saved register frees when its value's live range ends.
TEST(regalloc, callee_saved_shared_after_range_ends) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Ptr64, 0});
    func.instrs.push_back(CallC{"foo", {}, {}, {}});
    func.instrs.push_back(DerefLoad{1, 0, 0, VRegType::Int64});
    func.instrs.push_back(MovImm{2, VRegType::Ptr64, 0});
    func.instrs.push_back(CallC{"bar", {}, {}, {}});
    func.instrs.push_back(DerefLoad{3, 2, 0, VRegType::Int64});

    auto r = allocateRegisters(func, testPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RBX);
    EXPECT_EQ(r.usedCalleeSaved, vector<PhysReg>{X86Reg::RBX});
}

// When callee-saved registers run short, the value accessed more keeps one.
TEST(regalloc, callee_saved_pressure_keeps_most_used) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Ptr64, 0});
    func.instrs.push_back(MovImm{1, VRegType::Ptr64, 0});
    func.instrs.push_back(CallC{"foo", {}, {}, {}});
    func.instrs.push_back(DerefLoad{2, 1, 0, VRegType::Int64});
    func.instrs.push_back(DerefLoad{3, 1, 8, VRegType::Int64});
    func.instrs.push_back(DerefLoad{4, 0, 0, VRegType::Int64});
    func.instrs.push_back(DerefStore{1, 0, 2, VRegType::Int64});

    auto r = allocateRegisters(func, testPhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::RBX);
}

// Convert src: has last_any_use but no call_uses → allocCalleeSavedOrStack path
TEST(regalloc, convert_src_uses_callee_saved) {
    // r0 is used only as Convert source, not directly by a call.
    // It must be in a register (callee-saved) because it's needed by the Convert instruction.
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Int32,  10});              // r0 def at 0
    func.instrs.push_back(Convert{1, 0, VRegType::Int32, VRegType::Int64}); // r1 = (int64)r0; r0.last_any_use=1
    func.instrs.push_back(CallC{"foo", {1}, {}, {}});                             // r1 used by call

    auto r = allocateRegisters(func, testPhys);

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

// InitVar with a direct call use bypasses isVar→stack rule → gets arg register (no stack needed)
// InitVar (isVar) always goes to stack regardless of call uses — callers load from stack
TEST(regalloc, initvar_direct_call_use_always_stack) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int64, 10});
    func.instrs.push_back(CallC{"foo", {0}, {}, {}});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    // Stack layout: 8-byte slot for r0 → frameSize = alignUp(8,16) = 16
    EXPECT_EQ(r.frameSize, 16);
}

// InitVar with intervening call → still on stack (isVar always stack-allocated)
TEST(regalloc, initvar_with_intervening_call_always_stack) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int64, 10});  // r0 def at 0
    func.instrs.push_back(CallC{"foo", {}, {}, {}});                  // idx 1: intervening
    func.instrs.push_back(CallC{"bar", {0}, {}, {}});                 // r0 used at 2

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.frameSize, 16);
}

// Add result used directly by call → gets arg register; Add operands go to stack
TEST(regalloc, add_result_as_arg_register) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int64, 10});  // r0: stack (isVar, no call_use)
    func.instrs.push_back(InitVar{1, VRegType::Int64, 20});  // r1: stack
    func.instrs.push_back(Add{2, 0, 1, VRegType::Int64});    // r2 = r0+r1
    func.instrs.push_back(CallC{"foo", {2}, {}, {}});                 // r2 → %rdi

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    ASSERT_TRUE(r.regMap.at(1).isStack());
    ASSERT_FALSE(r.regMap.at(2).isStack());
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RDI);
}

// Convert result used directly by call → arg register; int32 source var → 4-byte stack slot
TEST(regalloc, convert_result_as_arg_register) {
    VFunc func;
    func.instrs.push_back(InitVar{0, VRegType::Int32, 10});              // r0: int32 stack var
    func.instrs.push_back(Convert{1, 0, VRegType::Int32, VRegType::Int64}); // r1 = (int64)r0
    func.instrs.push_back(CallC{"foo", {1}, {}, {}});                             // r1 → %rdi

    auto r = allocateRegisters(func, testPhys);

    // r0: isVar, no call_uses → stack; int32 → 4-byte slot
    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -4);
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
    func.instrs.push_back(BlockEnter{});
    func.instrs.push_back(InitVar{0, VRegType::Int64, 0});
    func.instrs.push_back(BlockLeave{{0}});
    // block 2: v1 (Int64) should reuse v0's slot
    func.instrs.push_back(BlockEnter{});
    func.instrs.push_back(InitVar{1, VRegType::Int64, 0});
    func.instrs.push_back(BlockLeave{{1}});

    auto r = allocateRegisters(func, testPhys);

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
    func.instrs.push_back(BlockEnter{});
    func.instrs.push_back(InitVar{0, VRegType::Int32, 0});
    func.instrs.push_back(BlockLeave{{0}});
    // block 2: v1 (Int64) — different size, must not reuse v0's slot
    func.instrs.push_back(BlockEnter{});
    func.instrs.push_back(InitVar{1, VRegType::Int64, 0});
    func.instrs.push_back(BlockLeave{{1}});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    ASSERT_TRUE(r.regMap.at(1).isStack());
    EXPECT_NE(r.regMap.at(0).stackOffset, r.regMap.at(1).stackOffset);
}

// Value defined before a call and used after it → needs callee-saved register
TEST(regalloc, callee_saved_across_call) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Ptr64,  0});  // r0: def at idx 0
    func.instrs.push_back(CallC{"puts", {}, {}, {}});                // call at idx 1 (between def and use)
    func.instrs.push_back(MovImm{1, VRegType::Int64, 42});  // r1: 42
    func.instrs.push_back(CallC{"printf", {0, 1}, {}, {}});         // r0 used at idx 3

    auto r = allocateRegisters(func, testPhys);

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
    func.instrs.push_back(CallC{"calloc", {}, {0}, {VRegType::Ptr64}});  // r0: def at idx 0
    func.instrs.push_back(CallC{"clock_gettime", {1, 0}, {}, {}});           // r0 used as arg at idx 1
    func.instrs.push_back(DerefLoad{2, 0, 0, VRegType::Int64});      // r0 dereferenced at idx 2

    auto r = allocateRegisters(func, testPhys);

    ASSERT_FALSE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::RBX);
}

// A single return value is bound straight to %rax only when nothing between
// its def and the return could clobber %rax.
TEST(regalloc, ret_value_in_rax_when_adjacent) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Int32, 1});
    func.instrs.push_back(MovImm{1, VRegType::Int32, 2});
    func.instrs.push_back(Add{2, 0, 1, VRegType::Int32});
    func.instrs.push_back(BlockLeave{});
    func.instrs.push_back(RetPln{{2}, {VRegType::Int32}});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_FALSE(r.regMap.at(2).isStack());
    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RAX);
}

TEST(regalloc, ret_value_across_call_not_in_rax) {
    VFunc func;
    func.instrs.push_back(MovImm{0, VRegType::Int32, 1});
    func.instrs.push_back(MovImm{1, VRegType::Int32, 2});
    func.instrs.push_back(Add{2, 0, 1, VRegType::Int32});
    func.instrs.push_back(CallC{"puts", {}, {}, {}});
    func.instrs.push_back(RetPln{{2}, {VRegType::Int32}});

    auto r = allocateRegisters(func, testPhys);

    EXPECT_TRUE(r.regMap.at(2).isStack() || r.regMap.at(2).reg != X86Reg::RAX);
}

// flo64 variable → 8-byte slot at -8(%rbp)
TEST(regalloc, stack_float64) {
    VFunc func;
    func.instrs.push_back(InitVarF{0, VRegType::Float64, ".LF0"});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(0).stackOffset, -8);
    EXPECT_EQ(r.regMap.at(0).type,        VRegType::Float64);
    EXPECT_EQ(r.frameSize, 16);
}

// flo32 variable → 4-byte slot at -4(%rbp)
TEST(regalloc, stack_float32) {
    VFunc func;
    func.instrs.push_back(InitVarF{0, VRegType::Float32, ".LF0"});

    auto r = allocateRegisters(func, testPhys);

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
    X86Reg::RAX,
    { X86Reg::RBX, X86Reg::R12, X86Reg::R13, X86Reg::R14, X86Reg::R15 },
    { X86Reg::RDI, X86Reg::RSI, X86Reg::RDX, X86Reg::R10, X86Reg::R8, X86Reg::R9 },
    { X86Reg::R10, X86Reg::R11 },
    {},
    x86Clobbers
};

// CallSys's 6 args use the Linux syscall ABI order: slot 3 (0-based) is %r10,
// not %rcx (which CallC/CallPln would use). %r10 is also emitter scratch, so
// that arg must NOT be bound directly to it -- it falls back to callee-saved.
TEST(regalloc, callsys_arg_register_table) {
    VFunc func;
    func.instrs.push_back(CallSys{1, {0, 1, 2, 3, 4, 5}, {}, {}});

    auto r = allocateRegisters(func, x86Phys);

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
    func.instrs.push_back(CallC{"f", {0, 1, 2, 3, 4, 5}, {}, {}});

    auto r = allocateRegisters(func, x86Phys);

    EXPECT_EQ(r.regMap.at(3).reg, X86Reg::RCX);
}

// A syscall overwrites only %rax, %rcx, %r11 and the argument registers it
// fills: a value bound for %rdi survives one that takes no argument.
TEST(regalloc, value_across_intervening_callsys) {
    for (bool sysArg : {false, true}) {
        VFunc func;
        func.instrs.push_back(MovImm{0, VRegType::Int32, 5});
        func.instrs.push_back(MovImm{1, VRegType::Int32, 6});
        if (sysArg) func.instrs.push_back(CallSys{1, {1}, {}, {}});
        else        func.instrs.push_back(CallSys{1, {}, {}, {}});
        func.instrs.push_back(CallC{"f", {0}, {}, {}});

        auto r = allocateRegisters(func, x86Phys);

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
    after.instrs.push_back(Div{3, 0, 1, I64});
    after.instrs.push_back(Add{4, 3, 2, I64});
    after.instrs.push_back(RetPln{{4}, {I64}});

    auto r = allocateRegisters(after, x86Phys);

    EXPECT_NE(r.regMap.at(2).reg, X86Reg::RDX);
    ASSERT_EQ(r.paramCopies.size(), 1u);
    EXPECT_EQ(r.paramCopies[0].srcArgReg, X86Reg::RDX);

    VFunc divisor;
    divisor.params = {{0, I64}, {1, I64}, {2, I64}};
    divisor.instrs.push_back(Div{3, 0, 2, I64});
    divisor.instrs.push_back(Add{4, 3, 1, I64});
    divisor.instrs.push_back(RetPln{{4}, {I64}});

    r = allocateRegisters(divisor, x86Phys);

    EXPECT_EQ(r.regMap.at(2).reg, X86Reg::RDX);
    EXPECT_TRUE(r.paramCopies.empty());
}

// -------- Float values in XMM registers --------

static const PlnTarget fltPhys = {
    { X86Reg::RDI, X86Reg::RSI }, { X86Reg::XMM0 }, X86Reg::RAX, { X86Reg::RBX }, {}, {},
    { X86Reg::XMM10, X86Reg::XMM11, X86Reg::XMM12 },
    x86Clobbers
};
static const VRegType F64 = VRegType::Float64;

TEST(regalloc, float_without_call_in_register) {
    VFunc func;
    func.instrs.push_back(InitVarF{0, F64, ".LF0"});
    func.instrs.push_back(Add{1, 0, 0, F64});
    func.instrs.push_back(RetPln{{1}, {F64}});

    auto r = allocateRegisters(func, fltPhys);

    EXPECT_EQ(r.regMap.at(0).reg, X86Reg::XMM10);
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::XMM11);
    EXPECT_EQ(r.regMap.at(1).homeOffset, 0);
    EXPECT_EQ(r.frameSize, 0);
}

// Kept in a register, it would cost a store and a reload: no cheaper than
// its two stack accesses.
TEST(regalloc, float_read_once_after_call_on_stack) {
    VFunc func;
    func.instrs.push_back(InitVarF{0, F64, ".LF0"});
    func.instrs.push_back(Add{1, 0, 0, F64});
    func.instrs.push_back(CallC{"f", {}, {}, {}});
    func.instrs.push_back(RetPln{{1}, {F64}});

    auto r = allocateRegisters(func, fltPhys);

    EXPECT_TRUE(r.regMap.at(1).isStack());
}

TEST(regalloc, float_read_often_after_call_homed) {
    VFunc func;
    func.instrs.push_back(InitVarF{0, F64, ".LF0"});
    func.instrs.push_back(Add{1, 0, 0, F64});      // idx 1
    func.instrs.push_back(CallC{"f", {}, {}, {}}); // idx 2
    func.instrs.push_back(Add{2, 1, 1, F64});
    func.instrs.push_back(Add{3, 2, 1, F64});
    func.instrs.push_back(RetPln{{3}, {F64}});

    auto r = allocateRegisters(func, fltPhys);

    const PhysLoc& v1 = r.regMap.at(1);
    ASSERT_FALSE(v1.isStack());
    EXPECT_LT(v1.homeOffset, 0);
    EXPECT_EQ(r.storesAfter.at(1), vector<VReg>{1});
    EXPECT_EQ(r.reloadsAfter.at(2), vector<VReg>{1});
}

// One read inside a loop with a call costs as much as reloading after the
// call each iteration; a second read tips it to a register.
TEST(regalloc, float_loop_weighting) {
    for (bool twice : {false, true}) {
        VFunc func;
        func.instrs.push_back(InitVarF{0, F64, ".LF0"});
        func.instrs.push_back(Add{1, 0, 0, F64});
        func.instrs.push_back(Label{"top"});
        func.instrs.push_back(CallC{"f", {}, {}, {}});
        if (twice) func.instrs.push_back(Add{2, 1, 1, F64});
        else       func.instrs.push_back(Neg{2, 1, F64});
        func.instrs.push_back(DerefStore{9, 0, 2, F64});
        func.instrs.push_back(Jmp{"top"});

        auto r = allocateRegisters(func, fltPhys);

        EXPECT_EQ(r.regMap.at(1).isStack(), !twice) << twice;
    }
}

TEST(regalloc, float_pressure_keeps_highest_gain) {
    static const PlnTarget onePhys = { {}, {}, X86Reg::RAX, {}, {}, {}, { X86Reg::XMM10 }, x86Clobbers };
    VFunc func;
    func.instrs.push_back(InitVarF{0, F64, ".LF0"});
    func.instrs.push_back(InitVarF{1, F64, ".LF1"});
    func.instrs.push_back(Add{2, 1, 1, F64});
    func.instrs.push_back(Add{3, 2, 1, F64});
    func.instrs.push_back(Add{4, 3, 0, F64});
    func.instrs.push_back(RetPln{{4}, {F64}});

    auto r = allocateRegisters(func, onePhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
    EXPECT_EQ(r.regMap.at(1).reg, X86Reg::XMM10);
}

TEST(regalloc, float_address_taken_on_stack) {
    VFunc func;
    func.instrs.push_back(InitVarF{0, F64, ".LF0"});
    func.instrs.push_back(LeaLocal{1, 0});
    func.instrs.push_back(Add{2, 0, 0, F64});
    func.instrs.push_back(CallC{"f", {1, 2}, {}, {}});

    auto r = allocateRegisters(func, fltPhys);

    EXPECT_TRUE(r.regMap.at(0).isStack());
}

// A param arriving in an XMM arg register is copied to its register, and to
// its home slot too when it lives across a call.
TEST(regalloc, float_param_homed) {
    VFunc func;
    func.params = {{0, F64}};
    func.instrs.push_back(CallC{"f", {}, {}, {}});
    func.instrs.push_back(Add{1, 0, 0, F64});
    func.instrs.push_back(Add{2, 1, 0, F64});
    func.instrs.push_back(RetPln{{2}, {F64}});

    auto r = allocateRegisters(func, fltPhys);

    const PhysLoc& p = r.regMap.at(0);
    ASSERT_FALSE(p.isStack());
    ASSERT_EQ(r.paramCopies.size(), 2u);
    EXPECT_EQ(r.paramCopies[0].dst.reg, p.reg);
    EXPECT_TRUE(r.paramCopies[1].dst.isStack());
    EXPECT_EQ(r.paramCopies[1].dst.stackOffset, p.homeOffset);
    EXPECT_EQ(r.reloadsAfter.at(0), vector<VReg>{0});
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
    func.instrs.push_back(MovImm{0, VRegType::Ptr64, 0});
    func.instrs.push_back(CallC{"puts", {0}, {}, {}});
    func.instrs.push_back(CallC{"puts", {0}, {}, {}});
    func.frameBlocks.push_back({4, 16});
    func.frameBlocks.push_back({3, 1});
    func.instrs.push_back(FrameAddr{1, 0});
    func.instrs.push_back(FrameAddr{2, 1});

    auto r = allocateRegisters(func, testPhys);

    ASSERT_EQ(r.usedCalleeSaved.size(), 1u);
    EXPECT_EQ(r.frameBlockOffsets.at(0), -16);
    EXPECT_EQ(r.frameBlockOffsets.at(1), -19);
    EXPECT_EQ(r.frameSize, 32);
}

