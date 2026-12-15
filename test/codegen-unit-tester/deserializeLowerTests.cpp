/// codegen unit tests for sa.json deserialization and lowering
///
/// @file deserializeLowerTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include "PlnDeserialize.h"
#include "PlnVCodeGen.h"

using json = nlohmann::json;

// Verifies the func-type:"syscall" call node's path through PlnDeserialize
// (sa.json -> SysCallExpr) and PlnVCodeGen (SysCallExpr -> CallSys VInstr),
// the codegen layers IT-2026-09-19-3205 adds. sa.json shapes below are
// copied from real `palan-sa` output (see test/testdata/sa/189_syscall_call.pa),
// not hand-guessed.

// Value context: init expression of a var-decl. hasRet is true, so a single
// dst vreg is allocated and retTypes carries the call's value-type.
TEST(syscall_lower, value_context) {
    json sa = json::parse(R"({
        "main": {"name":"t..main", "parameters":[]},
        "functions": [
            {"name":"main", "func-type":"palan", "parameters":[],
             "ret-type":{"type-kind":"prim","type-name":"int64"},
             "body":[
                {"stmt-type":"var-decl", "vars":[
                    {"name":"n", "var-type":{"type-kind":"prim","type-name":"int64"},
                     "init":{"expr-type":"call", "func-type":"syscall", "name":"write",
                             "syscall-number":1,
                             "args":[{"expr-type":"lit-int","value":"1",
                                      "value-type":{"type-kind":"prim","type-name":"int32"}}],
                             "value-type":{"type-kind":"prim","type-name":"int64"}}}
                ]},
                {"stmt-type":"return", "values":[
                    {"expr-type":"id","name":"n","value-type":{"type-kind":"prim","type-name":"int64"}}
                ]}
             ]}
        ]
    })");

    Module mod = deserialize(sa);
    VProg prog = PlnVCodeGen().generate(mod);

    const VFunc* mainFunc = nullptr;
    for (auto& f : prog.funcs) if (f.name == "main") mainFunc = &f;
    ASSERT_NE(mainFunc, nullptr);
    const CallSys* call = nullptr;
    for (auto& b : mainFunc->blocks)
        for (auto& instr : b.instrs)
            if (auto* c = std::get_if<CallSys>(&instr)) call = c;
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(call->num, 1);
    ASSERT_EQ(call->args.size(), 1u);
    ASSERT_EQ(call->dsts.size(), 1u);
    ASSERT_EQ(call->retTypes.size(), 1u);
    EXPECT_EQ(call->retTypes[0], VRegType::Int64);
}

// Statement context: the call is a bare ExprStmt. Even though the callee has
// a return value (value-type present, matching real sa.json for a
// statement-context call), the return is discarded -- 0 dsts, 0 retTypes.
TEST(syscall_lower, stmt_context_discards_return) {
    json sa = json::parse(R"({
        "main": {"name":"t..main", "parameters":[]},
        "functions": [
            {"name":"main", "func-type":"palan", "parameters":[],
             "body":[
                {"stmt-type":"expr", "body":
                    {"expr-type":"call", "func-type":"syscall", "name":"write",
                     "syscall-number":1,
                     "args":[{"expr-type":"lit-int","value":"1",
                              "value-type":{"type-kind":"prim","type-name":"int32"}}],
                     "value-type":{"type-kind":"prim","type-name":"int64"}}}
             ]}
        ]
    })");

    Module mod = deserialize(sa);
    VProg prog = PlnVCodeGen().generate(mod);

    const VFunc* mainFunc = nullptr;
    for (auto& f : prog.funcs) if (f.name == "main") mainFunc = &f;
    ASSERT_NE(mainFunc, nullptr);
    const CallSys* call = nullptr;
    for (auto& b : mainFunc->blocks)
        for (auto& instr : b.instrs)
            if (auto* c = std::get_if<CallSys>(&instr)) call = c;
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(call->num, 1);
    EXPECT_EQ(call->dsts.size(), 0u);
    EXPECT_EQ(call->retTypes.size(), 0u);
}

// Regression guard: an identically-shaped func-type:"palan" call must still
// deserialize to CallPln, not CallSys -- the "c"/"syscall"/else split in
// PlnDeserialize.cpp must not have broken the pre-existing fallthrough.
TEST(syscall_lower, palan_call_unaffected) {
    json sa = json::parse(R"({
        "main": {"name":"t..main", "parameters":[]},
        "functions": [
            {"name":"main", "func-type":"palan", "parameters":[],
             "body":[
                {"stmt-type":"expr", "body":
                    {"expr-type":"call", "func-type":"palan", "name":"helper", "args":[]}}
             ]}
        ]
    })");

    Module mod = deserialize(sa);
    VProg prog = PlnVCodeGen().generate(mod);

    const VFunc* mainFunc = nullptr;
    for (auto& f : prog.funcs) if (f.name == "main") mainFunc = &f;
    ASSERT_NE(mainFunc, nullptr);
    bool foundCallPln = false, foundCallSys = false;
    for (auto& b : mainFunc->blocks)
        for (auto& instr : b.instrs) {
            if (std::get_if<CallPln>(&instr)) foundCallPln = true;
            if (std::get_if<CallSys>(&instr)) foundCallSys = true;
        }
    EXPECT_TRUE(foundCallPln);
    EXPECT_FALSE(foundCallSys);
}

// palan-sa converts a shift count to the shifted value's type, so a literal
// count arrives inside a conversion.
static vector<VInstr> lowerReturnOf(const string& expr) {
    json sa = json::parse(R"({
        "main": {"name":"t..main", "parameters":[]},
        "functions": [
            {"name":"f", "func-type":"palan",
             "parameters":[{"name":"x","var-type":{"type-kind":"prim","type-name":"uint32"}}],
             "ret-type":{"type-kind":"prim","type-name":"uint32"},
             "body":[{"stmt-type":"return", "values":[)" + expr + R"(]}]}
        ]
    })");
    Module mod = deserialize(sa);
    VProg prog = PlnVCodeGen().generate(mod);
    vector<VInstr> instrs;
    for (auto& f : prog.funcs)
        if (f.name == "f")
            for (auto& b : f.blocks)
                instrs.insert(instrs.end(), b.instrs.begin(), b.instrs.end());
    return instrs;
}

static string shiftOf(const string& op, const string& count) {
    return R"({"expr-type":")" + op + R"(",
        "left":{"expr-type":"id","name":"x","value-type":{"type-kind":"prim","type-name":"uint32"}},
        "right":{"expr-type":"convert","from-type":{"type-kind":"prim","type-name":"int64"},
                 "src":{"expr-type":"lit-int","value":")" + count + R"(","value-type":{"type-kind":"prim","type-name":"int64"}},
                 "value-type":{"type-kind":"prim","type-name":"uint32"}},
        "value-type":{"type-kind":"prim","type-name":"uint32"}})";
}

TEST(shift_lower, literal_count_is_immediate) {
    vector<VInstr> instrs = lowerReturnOf(shiftOf("shr", "38"));
    const ShiftImm* s = nullptr;
    for (auto& i : instrs) {
        EXPECT_FALSE(holds_alternative<Shift>(i));
        if (auto* p = get_if<ShiftImm>(&i)) s = p;
    }
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(s->count, 6);
    EXPECT_EQ(s->op, ShiftOp::Shr);
}

TEST(shift_lower, literal_count_of_width_is_no_shift) {
    for (auto& i : lowerReturnOf(shiftOf("shl", "32"))) {
        EXPECT_FALSE(holds_alternative<Shift>(i));
        EXPECT_FALSE(holds_alternative<ShiftImm>(i));
    }
}
