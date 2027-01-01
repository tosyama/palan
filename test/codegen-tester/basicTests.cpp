/// codegen tests
///
/// @file basicTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include <fstream>
#include <regex>
#include <sstream>
#include "../test-base/testBase.h"
#include "../../src/codegen/PlnVProg.h"
#include "../../src/codegen/PlnRegAlloc.h"
#include "../../src/codegen/PlnX86Internal.h"

using namespace std;

// Generates the assembly and, when that succeeds, assembles it.
static string run_codegen(const string& sa_file, const string& asm_out)
{
    string err = execTestCommand("palan-codegen " + sa_file + " -o " + asm_out);
    if (!err.empty()) return err;
    return execTestCommand("as " + asm_out + " -o " + asm_out + ".o");
}

static string readFile(const string& path)
{
    ifstream f(path);
    ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static size_t countOccurrences(const string& text, const string& sub)
{
    size_t n = 0;
    for (size_t p = text.find(sub); p != string::npos; p = text.find(sub, p + sub.size()))
        n++;
    return n;
}

TEST(codegen, printf_int_literal) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/002_printf_int_literal.sa.json";
    string asmf = "out/002_printf_int_literal.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movq $42,"),    string::npos);
    ASSERT_NE(asm_text.find("%rdi"),         string::npos);
    ASSERT_NE(asm_text.find("%rsi"),         string::npos);
    ASSERT_NE(asm_text.find("call printf"),  string::npos);
}

// Verify that two sequential C calls each get correct argument registers.
// This exercises the multi-call path with the vector<VReg> CallC design.
// (Callee-saved register allocation is tested in the variable declaration tests.)
TEST(codegen, two_calls_arg_registers) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/003_two_calls.sa.json";
    string asmf = "out/003_two_calls.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // puts call: only %rdi, and no %al, which only a variadic callee reads
    ASSERT_NE(asm_text.find("%rdi\n\tcall puts"), string::npos);
    ASSERT_NE(asm_text.find("xorl %eax, %eax\n\tcall printf"), string::npos);
    // printf call: %rdi (format) and %rsi (integer 99)
    ASSERT_NE(asm_text.find("movq $99,"),    string::npos);
    ASSERT_NE(asm_text.find("%rsi"),         string::npos);
    ASSERT_NE(asm_text.find("call printf"),  string::npos);
}

TEST(codegen, var_decl_init) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/004_var_decl.sa.json";
    string asmf = "out/004_var_decl.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // x is initialized with 10 and passed to printf
    ASSERT_NE(asm_text.find("movq $10,"),       string::npos);
    ASSERT_NE(asm_text.find("call printf"),     string::npos);
}

TEST(codegen, addition) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/005_addition.sa.json";
    string asmf = "out/005_addition.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movq"),        string::npos);
    ASSERT_NE(asm_text.find("addq"),        string::npos);
    ASSERT_NE(asm_text.find("subq"),        string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, comparison) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/018_comparison.sa.json";
    string asmf = "out/018_comparison.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("cmpq"),        string::npos);
    ASSERT_NE(asm_text.find("setl"),        string::npos);
    ASSERT_NE(asm_text.find("sete"),        string::npos);
    ASSERT_NE(asm_text.find("movzbl"),      string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, convert_int32_to_int64) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/006_convert.sa.json";
    string asmf = "out/006_convert.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movslq"), string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, var_decl_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/007_var_decl_int32.sa.json";
    string asmf = "out/007_var_decl_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // int32 init must use movl, not movq
    ASSERT_NE(asm_text.find("movl $10,"),    string::npos);
    ASSERT_EQ(asm_text.find("movq $10,"),    string::npos);
    // int32 arg to printf must use 32-bit register (%esi), not 64-bit (%rsi)
    ASSERT_NE(asm_text.find(", %esi\n"),     string::npos);
    ASSERT_EQ(asm_text.find(", %rsi\n"),     string::npos);
    ASSERT_EQ(asm_text.find("movq -"),       string::npos);
    ASSERT_NE(asm_text.find("call printf"),  string::npos);
}

TEST(codegen, addition_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/008_addition_int32.sa.json";
    string asmf = "out/008_addition_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // int32 addition must use movl/addl, not movq/addq
    ASSERT_NE(asm_text.find("movl"),         string::npos);
    ASSERT_NE(asm_text.find("addl"),         string::npos);
    ASSERT_EQ(asm_text.find("addq"),         string::npos);
    ASSERT_NE(asm_text.find("call printf"),  string::npos);
}

TEST(codegen, uint_lit) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/010_uint_lit.sa.json";
    string asmf = "out/010_uint_lit.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movq $42,"), string::npos);  // lit-uint emits Int64 movq
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, ccall_as_expr) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/011_ccall_as_expr.sa.json";
    string asmf = "out/011_ccall_as_expr.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("call abs"),    string::npos);  // inner CCCall emitted
    ASSERT_NE(asm_text.find("call printf"), string::npos);  // outer call emitted
}

TEST(codegen, cast_narrowing_int64_to_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/009_cast_narrowing.sa.json";
    string asmf = "out/009_cast_narrowing.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movl "), string::npos);   // narrowing uses movl
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, callpln_retpln_regalloc) {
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

    f.linkBlocks();
    RegAllocResult ra = allocateRegisters(f, testPhysRegs);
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

TEST(codegen, palan_func_simple) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/012_palan_func_simple.sa.json";
    string asmf = "out/012_palan_func_simple.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("add:"),        string::npos);  // function label emitted
    ASSERT_NE(asm_text.find("call add"),    string::npos);  // caller invokes add
    ASSERT_NE(asm_text.find("ret"),         string::npos);  // ret instruction present
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, assign_stmt) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/013_assign.sa.json";
    string asmf = "out/013_assign.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("passthrough:"),  string::npos);  // function label emitted
    ASSERT_NE(asm_text.find("call passthrough"), string::npos);  // caller invokes passthrough
    ASSERT_EQ(asm_text.find("movl $0,"),      string::npos);  // y's initialization, overwritten unread, is dropped
    ASSERT_NE(asm_text.find("ret"),           string::npos);
    ASSERT_NE(asm_text.find("call printf"),   string::npos);
}

// Regression: named return with narrowing (Int64 -> Int32) must insert a Convert in
// sa_assign_stmt, and callee-saved registers used inside the function must be saved and
// restored in the prologue/epilogue.
TEST(codegen, named_ret_narrowing) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/014_named_ret_narrowing.sa.json";
    string asmf = "out/014_named_ret_narrowing.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("test:"),          string::npos);  // function label
    ASSERT_NE(asm_text.find("call test"),       string::npos);  // caller invokes test
    // Callee-saved register %rbx must be saved in prologue and restored before ret
    ASSERT_NE(asm_text.find("movq %rbx, -8(%rbp)"),   string::npos);  // save
    ASSERT_NE(asm_text.find("movq -8(%rbp), %rbx"),   string::npos);  // restore
    ASSERT_NE(asm_text.find("ret"),            string::npos);
}

// A named return value assigned twice keeps both writes in its slot, which the return reads.
TEST(codegen, named_ret_double_assign) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/015_named_ret_double_assign.sa.json";
    string asmf = "out/015_named_ret_double_assign.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("test:"),        string::npos);
    ASSERT_NE(asm_text.find("call test"),    string::npos);
    // The named return lives in a register, written by each assignment.
    static const regex store("movl %edi, %esi");
    ASSERT_EQ(distance(sregex_iterator(asm_text.begin(), asm_text.end(), store), sregex_iterator()), 2);
    ASSERT_NE(asm_text.find("movl %esi, %eax\n\tret"), string::npos);
    ASSERT_NE(asm_text.find("ret"),          string::npos);
}

TEST(codegen, multiret) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/016_multiret.sa.json";
    string asmf = "out/016_multiret.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("sumsOf:"),       string::npos);  // function label
    ASSERT_NE(asm_text.find("call sumsOf"),   string::npos);  // caller invokes sumsOf
    ASSERT_NE(asm_text.find("ret"),           string::npos);  // ret instruction
    ASSERT_NE(asm_text.find("call printf"),   string::npos);
}

TEST(codegen, helloworld_asm_output) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/001_helloworld.sa.json";
    string asmf = "out/001_helloworld.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find(".rodata"),        string::npos);
    ASSERT_NE(asm_text.find(".str0"),          string::npos);
    ASSERT_NE(asm_text.find("Hello World!\\n"), string::npos);
    ASSERT_NE(asm_text.find(".text"),          string::npos);
    ASSERT_NE(asm_text.find("\t.globl helloworld..main\nhelloworld..main:\n"), string::npos);
    ASSERT_NE(asm_text.find("%rdi"),           string::npos);
    ASSERT_NE(asm_text.find("call printf"),    string::npos);
    ASSERT_EQ(asm_text.find("_start"),         string::npos);
}

TEST(codegen, block_stmt) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/017_block.sa.json";
    string asmf = "out/017_block.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // block generates valid asm: printf call and return
    ASSERT_NE(asm_text.find("call printf"), string::npos);
    ASSERT_NE(asm_text.find("\tleave\n\tret\n"), string::npos);
    // no extra block-related assembly instructions leaked
    ASSERT_EQ(asm_text.find("BlockEnter"),  string::npos);
    ASSERT_EQ(asm_text.find("BlockLeave"),  string::npos);
}

TEST(codegen, if_stmt) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/019_if_stmt.sa.json";
    string asmf = "out/019_if_stmt.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // condition: the comparison jumps to the end label when false
    ASSERT_NE(asm_text.find("\tcmpq $5, %rax\n\tjge .Lif0_end\n"), string::npos);
    ASSERT_NE(asm_text.find(".Lif0_end:"),  string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
    // no else: no jmp instruction
    ASSERT_EQ(asm_text.find("\tjmp "),      string::npos);
}

TEST(codegen, if_else_stmt) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/020_if_else_stmt.sa.json";
    string asmf = "out/020_if_else_stmt.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // conditional jump to else label
    ASSERT_NE(asm_text.find("\tcmpq $5, %rax\n\tjge .Lif0_else\n"), string::npos);
    ASSERT_NE(asm_text.find(".Lif0_else:"),      string::npos);
    ASSERT_NE(asm_text.find(".Lif0_end:"),       string::npos);
    // unconditional jmp to end after then-block
    ASSERT_NE(asm_text.find("\tjmp .Lif0_end"),  string::npos);
    ASSERT_NE(asm_text.find("call printf"),      string::npos);
}

TEST(codegen, unary_minus) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/021_unary_minus.sa.json";
    string asmf = "out/021_unary_minus.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("negq"),        string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, sub_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/022_sub_int32.sa.json";
    string asmf = "out/022_sub_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("subl"),        string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, mul_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/023_mul_int32.sa.json";
    string asmf = "out/023_mul_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("imull"),       string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, neg_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/024_neg_int32.sa.json";
    string asmf = "out/024_neg_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("negl"),        string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, cmp_int32) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/025_cmp_int32.sa.json";
    string asmf = "out/025_cmp_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("cmpl"),        string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, div_rhs_in_rax) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/026_div_rhs_in_rax.sa.json";
    string asmf = "out/026_div_rhs_in_rax.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // The return value is also the divisor; idivq overwrites %rax, so the
    // value must live elsewhere until the return.
    ASSERT_EQ(asm_text.find("movq %rax, %r10"), string::npos);
    ASSERT_NE(asm_text.find("idivq %rbx"),      string::npos);
    ASSERT_NE(asm_text.find("movq %rbx, %rax"), string::npos);
}

TEST(codegen, while_loop) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/027_while_loop.sa.json";
    string asmf = "out/027_while_loop.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // while loop: start/end labels
    ASSERT_NE(asm_text.find(".Lwhile0_start:"),      string::npos);
    ASSERT_NE(asm_text.find(".Lwhile0_end:"),        string::npos);
    // rotated: the loop's test follows the body and jumps back to it when true; entered
    // without one, as 0 < 3 is known
    ASSERT_NE(asm_text.find("\tmovq $0, %rsi\n\t.p2align 4\n.Lwhile0_body:\n"), string::npos);
    ASSERT_NE(asm_text.find("\tcmpq $3, %rsi\n\tjl .Lwhile0_body\n"), string::npos);
    ASSERT_NE(asm_text.find("call printf"),          string::npos);
    // The function and the loop head start at 16-byte boundaries; the test, reached forward, does not.
    ASSERT_NE(asm_text.find("\t.p2align 4\n\t.globl"),           string::npos);
    ASSERT_NE(asm_text.find("\t.p2align 4\n.Lwhile0_body:"),      string::npos);
    ASSERT_EQ(asm_text.find("\t.p2align 4\n.Lwhile0_start:"),     string::npos);
}

TEST(codegen, int8_var) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/029_int8_var.sa.json";
    string asmf = "out/029_int8_var.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // Int8 variable whose address is taken → 1-byte stack slot: movb and a 1-byte offset
    ASSERT_NE(asm_text.find("movb $5, -1(%rbp)"), string::npos);
}

TEST(codegen, void_func) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/028_void_func.sa.json";
    string asmf = "out/028_void_func.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // void function: label present, leave+ret emitted
    ASSERT_NE(asm_text.find("greet:"),   string::npos);
    ASSERT_NE(asm_text.find("leave"),    string::npos);
    ASSERT_NE(asm_text.find("\tret"),    string::npos);
    // caller: call instruction present, but no movq %rax after it
    ASSERT_NE(asm_text.find("call greet"), string::npos);
    // no return-value move: greet returns void so %rax is not copied anywhere
    size_t call_pos = asm_text.find("call greet");
    ASSERT_NE(call_pos, string::npos);
    string after_call = asm_text.substr(call_pos + string("call greet").size(), 30);
    ASSERT_EQ(after_call.find("movq %rax"), string::npos);
}

TEST(codegen, float_var_decl) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/030_float_var_decl.sa.json";
    string asmf = "out/030_float_var_decl.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // float constants in .rodata
    ASSERT_NE(asm_text.find(".double 3.14"), string::npos);
    ASSERT_NE(asm_text.find(".float 1.5"),   string::npos);
    // flo64 load/store
    ASSERT_NE(asm_text.find("movsd"), string::npos);
    // flo32 load/store
    ASSERT_NE(asm_text.find("movss"), string::npos);
    // int literal adopted float type: emitted as float constant in .rodata
    ASSERT_NE(asm_text.find(".double 5"), string::npos);
    ASSERT_NE(asm_text.find(".float 3"),  string::npos);
}

TEST(codegen, float_arg) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/031_float_arg.sa.json";
    string asmf = "out/031_float_arg.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // float constant in .rodata (variable and literal)
    ASSERT_NE(asm_text.find(".double 3.14"), string::npos);
    ASSERT_NE(asm_text.find(".double 1.5"),  string::npos);
    // float arg loaded into xmm0
    ASSERT_NE(asm_text.find("%xmm0"), string::npos);
    // al set to 1 (one float XMM arg)
    ASSERT_NE(asm_text.find("movl $1, %eax"), string::npos);
}

TEST(codegen, float_mixed_args) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/032_float_mixed_args.sa.json";
    string asmf = "out/032_float_mixed_args.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // int args go to integer registers, float arg goes to xmm0
    ASSERT_NE(asm_text.find("%rsi"), string::npos);   // first int arg (a)
    ASSERT_NE(asm_text.find("%rdx"), string::npos);   // second int arg (b)
    ASSERT_NE(asm_text.find("%xmm0"), string::npos);  // float arg (x)
    // al = 1 (one float XMM arg)
    ASSERT_NE(asm_text.find("movl $1, %eax"), string::npos);
}

TEST(codegen, uint_convert) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/033_uint_convert.sa.json";
    string asmf = "out/033_uint_convert.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // uint8 var init: 1-byte slot
    ASSERT_NE(asm_text.find("movb $5,"), string::npos);
    // uint8 → uint32 widening: zero-extend byte to long
    ASSERT_NE(asm_text.find("movzbl"), string::npos);
    // uint8 → flo64: zero-extend to 64-bit then convert
    ASSERT_NE(asm_text.find("movzbq"), string::npos);
    // uint16 → flo64: zero-extend word to 64-bit then convert
    ASSERT_NE(asm_text.find("movzwq"), string::npos);
    // uint8/uint16/uint32 → flo64: cvtsi2sdq %rax used in all three paths
    ASSERT_NE(asm_text.find("cvtsi2sdq %rax,"), string::npos);
}

TEST(codegen, int_convert_extra) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/034_int_convert_extra.sa.json";
    string asmf = "out/034_int_convert_extra.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // int8 → int16: sign-extend byte to word
    ASSERT_NE(asm_text.find("movsbw"), string::npos);
    // int8 → int64: sign-extend byte to quad
    ASSERT_NE(asm_text.find("movsbq"), string::npos);
    // int16 → int64: sign-extend word to quad
    ASSERT_NE(asm_text.find("movswq"), string::npos);
    // int32 → int8: narrowing (low byte only)
    ASSERT_NE(asm_text.find("movb"), string::npos);
}

TEST(codegen, float32_convert) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/035_float32_convert.sa.json";
    string asmf = "out/035_float32_convert.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // flo64 → flo32
    ASSERT_NE(asm_text.find("cvtsd2ss"), string::npos);
    // flo32 → int32
    ASSERT_NE(asm_text.find("cvttss2sil"), string::npos);
    // flo32 → int64
    ASSERT_NE(asm_text.find("cvttss2siq"), string::npos);
    // flo64 → int32
    ASSERT_NE(asm_text.find("cvttsd2sil"), string::npos);
    // int32 → flo32
    ASSERT_NE(asm_text.find("cvtsi2ssl"), string::npos);
    // int64 → flo32
    ASSERT_NE(asm_text.find("cvtsi2ssq"), string::npos);
    // int8/int16 → float: sign-extend via %rax then convert
    ASSERT_NE(asm_text.find("movsbq"), string::npos);   // int8 path
    ASSERT_NE(asm_text.find("movswq"), string::npos);   // int16 path
}

TEST(codegen, uint_widen_narrow) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/036_uint_widen_narrow.sa.json";
    string asmf = "out/036_uint_widen_narrow.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // uint8 → uint16: zero-extend byte to word
    ASSERT_NE(asm_text.find("movzbw"), string::npos);
    // uint8 → uint64: zero-extend byte to quad
    ASSERT_NE(asm_text.find("movzbq"), string::npos);
    // uint16 → uint32: zero-extend word to long
    ASSERT_NE(asm_text.find("movzwl"), string::npos);
    // uint16 → uint64: zero-extend word to quad
    ASSERT_NE(asm_text.find("movzwq"), string::npos);
    // uint32 → uint64: movl zero-extends implicitly
    // (uint8/16/32 → flo32): cvtsi2ssq %rax
    ASSERT_NE(asm_text.find("cvtsi2ssq %rax,"), string::npos);
}

TEST(codegen, float_arith) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/037_float_arith.sa.json";
    string asmf = "out/037_float_arith.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("addsd"), string::npos);
    ASSERT_NE(asm_text.find("subsd"), string::npos);
    ASSERT_NE(asm_text.find("mulsd"), string::npos);
    ASSERT_NE(asm_text.find("divsd"), string::npos);
    ASSERT_NE(asm_text.find("addss"), string::npos);
    ASSERT_NE(asm_text.find("subss"), string::npos);
    ASSERT_NE(asm_text.find("mulss"), string::npos);
    ASSERT_NE(asm_text.find("divss"), string::npos);
}

TEST(codegen, float_cmp) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/038_float_cmp.sa.json";
    string asmf = "out/038_float_cmp.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("ucomisd"), string::npos);
    // A NaN sets CF, so '<' is '>' with the operands swapped, and '==' needs PF clear.
    ASSERT_NE(asm_text.find("\tmovsd .LF1(%rip), %xmm8\n\tucomisd .LF0(%rip), %xmm8\n\tseta"), string::npos);
    ASSERT_NE(asm_text.find("\tsete %sil\n\tsetnp %al\n\tandb %al, %sil\n"), string::npos);
}

TEST(codegen, float_neg) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/039_float_neg.sa.json";
    string asmf = "out/039_float_neg.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("xorpd"), string::npos);  // flo64 neg
    ASSERT_NE(asm_text.find("xorps"), string::npos);  // flo32 neg
    ASSERT_NE(asm_text.find("\t.p2align 4\n.neg_mask_f64:\n\t.quad 0x8000000000000000, 0\n"), string::npos);
    ASSERT_NE(asm_text.find("\t.p2align 4\n.neg_mask_f32:\n\t.long 0x80000000, 0, 0, 0\n"), string::npos);
}

TEST(codegen, array_buf) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/040_array_buf.sa.json";
    string asmf = "out/040_array_buf.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("call malloc"), string::npos);
    ASSERT_NE(asm_text.find("call free"),   string::npos);
    ASSERT_NE(asm_text.find("movq %rax,"),  string::npos);
    ASSERT_NE(asm_text.find("%rdi"),        string::npos);
}

TEST(codegen, arr_rw) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/041_arr_rw.sa.json";
    string asmf = "out/041_arr_rw.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // arr-index read via DerefLoad
    ASSERT_NE(asm_text.find("movl (%r"), string::npos);
    // arr-assign write via DerefStore
    ASSERT_NE(asm_text.find(", (%r"),    string::npos);
}

TEST(codegen, deref_load_reg_addr) {
    // Exercises emitInstrDerefLoad when addr is in a physical register (not stack).
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/042_deref_load_reg.sa.json";
    string asmf = "out/042_deref_load_reg.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movl (%r"), string::npos);
}

TEST(codegen, deref_store_reg_src) {
    // Exercises emitInstrDerefStore when src is in a physical register (not stack).
    // Uses scale=1 (uint8) to keep vreg count low so src stays in a register.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/042_arr_rw_scale1.sa.json";
    string asmf = "out/042_arr_rw_scale1.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // src comes from the register itself, not the scratch %al
    ASSERT_NE(asm_text.find("movb %dil, (%rsi)"), string::npos);
}

TEST(codegen, deref_idx_int32_extend) {
    // Verifies that int32 index is sign-extended (movslq) rather than zero-loaded (movq).
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/043_deref_idx_int32.sa.json";
    string asmf = "out/043_deref_idx_int32.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movslq"), string::npos);
}

TEST(codegen, logical_ops) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/044_logical_ops.sa.json";
    string asmf = "out/044_logical_ops.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // A value is 0 unless the condition, short-circuited, reaches the store of 1.
    // logical-and: either operand false jumps past it
    ASSERT_NE(asm_text.find(".Lbool0_end:"),     string::npos);
    ASSERT_NE(asm_text.find("je .Lbool0_end"),   string::npos);
    // logical-or: a true left operand skips the right one
    ASSERT_NE(asm_text.find("jne .Llor2_skip"),  string::npos);
    ASSERT_NE(asm_text.find("je .Lbool1_end"),   string::npos);
    // logical-not: a true operand jumps past it
    ASSERT_NE(asm_text.find("jne .Lbool3_end"),  string::npos);
}

TEST(codegen, if_not) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/045_if_not.sa.json";
    string asmf = "out/045_if_not.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);

    // No intermediate .Lnot* label: LogicalNot must not be materialized
    ASSERT_EQ(asm_text.find(".Lnot"),            string::npos);

    // if (!x): condition inverted → jne (not je) past the if, whose end only
    // jumps on to the loop's test
    ASSERT_NE(asm_text.find("jne .Lwhile1_start"), string::npos);
    ASSERT_EQ(asm_text.find("je .Lif0_end"),     string::npos);

    // while (!x) { break; }: a zero x leads through the body out of the loop
    ASSERT_NE(asm_text.find("je .Lwhile1_end"), string::npos);
    ASSERT_NE(asm_text.find(".Lwhile1_start:"),  string::npos);
}

TEST(codegen, if_and) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/046_if_and.sa.json";
    string asmf = "out/046_if_and.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);

    // No .Lland* label: LogicalAnd must not be materialized in branch context
    ASSERT_EQ(asm_text.find(".Lland"), string::npos);

    // if (a && b): both operands jump past the if, whose end only jumps on to the loop's test
    ASSERT_NE(asm_text.find("je .Lwhile1_start\n\ttestq %r12, %r12\n\tje .Lwhile1_start"), string::npos);

    // while (a && b): a false leaves the loop, b true goes back to the body
    ASSERT_NE(asm_text.find("je .Land2_skip"),    string::npos);
    ASSERT_NE(asm_text.find("jne .Lwhile1_body"), string::npos);
    ASSERT_NE(asm_text.find(".Lwhile1_start:"),   string::npos);
}

TEST(codegen, if_or) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/047_if_or.sa.json";
    string asmf = "out/047_if_or.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);

    // No _true: label: LogicalOr must not be materialized in branch context
    ASSERT_EQ(asm_text.find("_true:"),          string::npos);

    // if (a || b): left true → jne to skip label; right false → je past the if
    ASSERT_NE(asm_text.find("jne .Llor"),       string::npos);
    ASSERT_NE(asm_text.find("je .Lwhile2_start"), string::npos);

    // while (a || b): either true goes back to the body
    ASSERT_NE(asm_text.find("testq %rbx, %rbx\n\tjne .Lwhile2_body"), string::npos);
    ASSERT_NE(asm_text.find("testq %r12, %r12\n\tjne .Lwhile2_body"), string::npos);
    ASSERT_NE(asm_text.find(".Lwhile2_start:"), string::npos);
}

TEST(codegen, if_or_complex) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/048_if_or_complex.sa.json";
    string asmf = "out/048_if_or_complex.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);

    // if (!a || b): lowerBranchCondTrue(LogicalNot) → je to lor skip label
    ASSERT_NE(asm_text.find("je .Llor1_skip"),  string::npos);
    // when b is zero, a is known not to be, which decides the next if too
    ASSERT_NE(asm_text.find("je .Llor3_skip"),  string::npos);

    // if ((a || b) || c): lowerBranchCondTrue(LogicalOr) → two jne to lor skip label
    ASSERT_NE(asm_text.find("jne .Llor3_skip"), string::npos);
    ASSERT_NE(asm_text.find("je .Lif2_end"),    string::npos);

    // if ((a && b) || c): lowerBranchCondTrue(LogicalAnd) → .Land inner skip label
    ASSERT_NE(asm_text.find(".Land6_skip:"),    string::npos);
    ASSERT_NE(asm_text.find("jne .Llor5_skip"), string::npos);
    ASSERT_NE(asm_text.find("je .Lif4_end"),    string::npos);
}

TEST(codegen, deref_idx_small_types) {
    // Both register- and stack-slot-held index operands (a variable whose
    // address is taken), for every small integer type, sign/zero-extend
    // correctly before use as an array index.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/049_deref_idx_small_types.sa.json";
    string asmf = "out/049_deref_idx_small_types.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);

    ASSERT_NE(asm_text.find("movsbq %sil, %r8"),      string::npos);
    ASSERT_NE(asm_text.find("movsbq -9(%rsp), %rsi"), string::npos);
    ASSERT_NE(asm_text.find("movswq %si, %r8"),       string::npos);
    ASSERT_NE(asm_text.find("movswq -10(%rsp), %rsi"), string::npos);
    ASSERT_NE(asm_text.find("movzbq %sil, %r8"),      string::npos);
    ASSERT_NE(asm_text.find("movzbq -16(%rsp), %rsi"), string::npos);
    ASSERT_NE(asm_text.find("movzwq %si, %r8"),       string::npos);
    ASSERT_NE(asm_text.find("movzwq -16(%rsp), %rsi"), string::npos);
    // A uint32 is an index as it is: loaded with movl, which clears the upper half.
    ASSERT_NE(asm_text.find("\tmovl -16(%rsp), %r11d\n\tmovl (%rdi, %r11, 4), %eax\n"), string::npos);
}

TEST(codegen, embed_arr) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/050_embed_arr.sa.json";
    string asmf = "out/050_embed_arr.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // Row stride multiply: inner-size(4) * sizeof(int32)(4) = 16
    ASSERT_NE(asm_text.find("imulq $16"), string::npos);
    ASSERT_NE(asm_text.find("movl (%r"),  string::npos);  // element read: DerefLoad
    ASSERT_NE(asm_text.find(", (%r"),     string::npos);  // element write: DerefStore
}

TEST(codegen, embed_arr_var_row) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/051_embed_arr_var_row.sa.json";
    string asmf = "out/051_embed_arr_var_row.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // Variable-stride row access is a runtime multiply (register x register), not an immediate.
    ASSERT_NE(asm_text.find("imulq %r"),   string::npos);
    ASSERT_NE(asm_text.find("addq "),      string::npos);
    ASSERT_NE(asm_text.find("movl (%r"),   string::npos);
}

TEST(codegen, float_in_block) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/052_float_in_block.sa.json";
    string asmf = "out/052_float_in_block.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // Both a FloLit and an IntLit-as-float (flo64 y = 2) declared inside a
    // block must be tracked by blockVarStack_ for scope cleanup.
    ASSERT_NE(asm_text.find(".double 3.14"), string::npos);
    ASSERT_NE(asm_text.find(".double 2"),    string::npos);
    ASSERT_NE(asm_text.find("movsd"),        string::npos);
}

TEST(codegen, field_access) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/053_field_access.sa.json";
    string asmf = "out/053_field_access.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find(", (%r"),  string::npos);  // DerefStore, offset 0
    ASSERT_NE(asm_text.find("8(%r"),   string::npos);  // offset-8 field, load and store
    ASSERT_NE(asm_text.find("(%r"),    string::npos);  // DerefLoad, offset 0
}

// r.tl.x / r.tl.y: r holds a pointer to Point at offset 0, so each access
// first DerefLoads r[0] to get the pointer, then DerefStores/DerefLoads
// through it at offsets 0 and 8.
TEST(codegen, ptr_field_access) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/058_ptr_field_access.sa.json";
    string asmf = "out/058_ptr_field_access.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("(%r"),  string::npos);
    ASSERT_NE(asm_text.find("8(%r"), string::npos);  // field y, offset 8
}

// Verify that Mixed { int32 a; int64 b; } is laid out with C ABI offsets:
//   a at offset 0  (int32 → movl, no numeric prefix)
//   b at offset 8  (int64 → movq, 4-byte padding proven by offset 8 not 4)
//   total size 16  (calloc second arg = $16)
TEST(codegen, struct_c_abi_layout) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/055_struct_c_abi_layout.sa.json";
    string asmf = "out/055_struct_c_abi_layout.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("$16,"),   string::npos);
    ASSERT_NE(asm_text.find("movl"),   string::npos);
    ASSERT_NE(asm_text.find(", (%r"),  string::npos);
    ASSERT_NE(asm_text.find("(%r"),    string::npos);
    ASSERT_NE(asm_text.find("8(%r"),   string::npos);
}

// Verify that Trailing { int64 a; int32 b; } has trailing padding:
//   a at offset 0  (int64 → movq)
//   b at offset 8  (int32 → movl)
//   total size 16  (not 12 — 4 trailing bytes pad to max-align multiple)
TEST(codegen, struct_trailing_pad) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/056_struct_trailing_pad.sa.json";
    string asmf = "out/056_struct_trailing_pad.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("$16,"),   string::npos);
    ASSERT_EQ(asm_text.find("$12,"),   string::npos);
    ASSERT_NE(asm_text.find("movq"),   string::npos);
    ASSERT_NE(asm_text.find(", (%r"),  string::npos);
    ASSERT_NE(asm_text.find("movl"),   string::npos);
    ASSERT_NE(asm_text.find(" 8(%r"),  string::npos);
    ASSERT_EQ(asm_text.find(" 4(%r"),  string::npos);
}

// Verify that Multi { int8 a; int32 b; int64 c; } has two padding gaps:
//   a at offset 0  (int8  → movb)
//   b at offset 4  (int32 → movl)  — 3-byte pad after a
//   c at offset 8  (int64 → movq)
//   total size 16
TEST(codegen, struct_multi_pad) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/057_struct_multi_pad.sa.json";
    string asmf = "out/057_struct_multi_pad.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("$16,"),  string::npos);
    ASSERT_NE(asm_text.find("movb"),  string::npos);
    ASSERT_NE(asm_text.find("(%r"),   string::npos);
    ASSERT_NE(asm_text.find("movl"),  string::npos);
    ASSERT_NE(asm_text.find("4(%r"),  string::npos);
    ASSERT_NE(asm_text.find("movq"),  string::npos);
    ASSERT_NE(asm_text.find("8(%r"),  string::npos);
}

// Six struct pointers used alike exhaust the callee-saved registers; p1, living longest, spills.
TEST(codegen, deref_stack_spill) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/054_deref_stack_spill.sa.json";
    string asmf = "out/054_deref_stack_spill.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("(%rbp), %r10"), string::npos);  // p1 reloaded before deref
    ASSERT_NE(asm_text.find(", (%r10)"),     string::npos);  // DerefStore via reload
    ASSERT_NE(asm_text.find("(%r10),"),      string::npos);  // DerefLoad via reload
}

// Six Widget struct pointers living across a call exhaust the callee-saved
// registers; for the spilled one, w.tris[0].x's address folds into the load
// through the reloaded pointer.
TEST(codegen, calcaddr_stack_spill) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/059_calcaddr_stack_spill.sa.json";
    string asmf = "out/059_calcaddr_stack_spill.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\tmovq -48(%rbp), %r10\n\tmovq (%r10), %rsi\n"), string::npos);
    ASSERT_EQ(asm_text.find("leaq (%r10)"), string::npos);
}

// Regression: an address-taken CallC result (`x`, then `@x`) must be forced
// to a stack slot rather than left in a register.
TEST(codegen, addr_of_forces_stack) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/060_addr_of_forces_stack.sa.json";
    string asmf = "out/060_addr_of_forces_stack.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // x's CallC result goes straight to a stack slot (not %rax or a
    // callee-saved register), and its address loads from that same slot
    // into use_ptr's first argument register.
    ASSERT_NE(asm_text.find("call get_val\n\tmovq %rax, -8(%rbp)\n"), string::npos);
    ASSERT_NE(asm_text.find("leaq -8(%rbp), %rdi\n"), string::npos);
}

// An address-taken variable with no initializer (`int64 x;`) still gets a stack slot.
TEST(codegen, addr_of_no_init) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/061_addr_of_no_init.sa.json";
    string asmf = "out/061_addr_of_no_init.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // x gets a stack slot even though it's never written to before its address
    // is taken and passed to set_val.
    ASSERT_NE(asm_text.find("leaq -8(%rbp), %rdi\n"), string::npos);
}

// Twelve simultaneous addr-of results exhaust the registers, forcing the
// twelfth LeaLocal destination itself to spill to the stack.
TEST(codegen, addr_of_dst_stack_spill) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/062_addr_of_dst_stack_spill.sa.json";
    string asmf = "out/062_addr_of_dst_stack_spill.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("(%rbp), %r11\n\tmovq %r11, "), string::npos);
}

TEST(codegen, sign_cross_widen) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/063_sign_cross_widen.sa.json";
    string asmf = "out/063_sign_cross_widen.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // Widening must extend according to the SOURCE's signedness: unsigned
    // sources zero-extend even when the destination type is signed.
    ASSERT_NE(asm_text.find("movzbq"), string::npos);  // uint8 -> int64
    ASSERT_NE(asm_text.find("movzwq"), string::npos);  // uint16 -> int64
    ASSERT_EQ(asm_text.find("movsbq"), string::npos);  // must not sign-extend
    ASSERT_EQ(asm_text.find("movswq"), string::npos);
    ASSERT_EQ(asm_text.find("movslq"), string::npos);  // uint32 -> int64 must not sign-extend
}

TEST(codegen, sign_cross_narrow) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/064_sign_cross_narrow.sa.json";
    string asmf = "out/064_sign_cross_narrow.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // Widening must extend according to the SOURCE's signedness: signed
    // sources sign-extend even when the destination type is unsigned.
    ASSERT_NE(asm_text.find("movsbq"), string::npos);  // int8 -> uint64
    ASSERT_NE(asm_text.find("movswl"), string::npos);  // int16 -> uint32
    ASSERT_EQ(asm_text.find("movzbq"), string::npos);  // must not zero-extend
    ASSERT_EQ(asm_text.find("movzwl"), string::npos);
    // Narrowing (int64 -> uint8) and same-width sign reinterpretation
    // (int32 -> uint32) just reference the low bits; no dedicated mnemonic.
    ASSERT_NE(asm_text.find("movb"), string::npos);
    ASSERT_NE(asm_text.find("movl"), string::npos);
}

TEST(codegen, float_to_uint) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/065_float_to_uint.sa.json";
    string asmf = "out/065_float_to_uint.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // flo64 -> uint32/uint8: must use the 64-bit form (32-bit form's signed
    // result cannot represent a uint32 above INT32_MAX).
    ASSERT_NE(asm_text.find("cvttsd2siq"), string::npos);
    // flo64 -> int8: signed narrow destinations reuse the 32-bit form.
    ASSERT_NE(asm_text.find("cvttsd2sil"), string::npos);
}

TEST(codegen, uint32_arith) {
    // Regression: Uint32 arithmetic used to emit 64-bit-width instructions
    // (addq/imulq) against 32-bit-sized registers, which the assembler rejects.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/066_uint32_arith.sa.json";
    string asmf = "out/066_uint32_arith.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("addl"),  string::npos);
    ASSERT_NE(asm_text.find("imull"), string::npos);
    ASSERT_EQ(asm_text.find("addq %r"),  string::npos);
    ASSERT_EQ(asm_text.find("imulq %r"), string::npos);
}

TEST(codegen, uint_lit_narrow) {
    // Regression: a uint32 initialized from a `u`-suffixed literal used to be
    // treated as Uint64 regardless of its declared 32-bit width.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/067_uint_lit_narrow.sa.json";
    string asmf = "out/067_uint_lit_narrow.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movl $4042322160"), string::npos);
    ASSERT_NE(asm_text.find("addl"), string::npos);
    ASSERT_EQ(asm_text.find("movq $4042322160"), string::npos);
    ASSERT_EQ(asm_text.find("addq %r"), string::npos);
}

TEST(codegen, bitwise_ops) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/068_bitwise_ops.sa.json";
    string asmf = "out/068_bitwise_ops.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("andq"), string::npos);
    ASSERT_NE(asm_text.find("orq"),  string::npos);
    ASSERT_NE(asm_text.find("xorq"), string::npos);
    ASSERT_NE(asm_text.find("notq"), string::npos);
    ASSERT_NE(asm_text.find("call printf"), string::npos);
}

TEST(codegen, c_global) {
    // A name bound to a static slot (here the C global `stderr`) is read with
    // LeaLabel+DerefLoad, with no dedicated VInstr of its own.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/069_c_global.sa.json";
    string asmf = "out/069_c_global.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("leaq stderr(%rip), %r"), string::npos);
    ASSERT_NE(asm_text.find("movq (%r"), string::npos);
    ASSERT_NE(asm_text.find("call fprintf"), string::npos);
}

// Fixture-only functions (get_flo/get_mixed/get_big, unresolved at link
// time) cover every SysV struct-return eightbyte class, so these only
// assemble the output, never link it.

TEST(codegen, struct_ret_sse) {
    // 1 eightbyte, all SSE: struct { flo64 x; } returned in %xmm0 only.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/070_struct_ret_sse.sa.json";
    string asmf = "out/070_struct_ret_sse.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("call get_flo"),  string::npos);
    ASSERT_NE(asm_text.find("movsd %xmm0,"),  string::npos);
    ASSERT_EQ(asm_text.find("%rdx"),          string::npos);
}

TEST(codegen, struct_ret_mixed) {
    // 2 eightbytes, INTEGER+SSE mixed: struct { int64 a; flo64 b; } returned
    // in %rax/%xmm0, second eightbyte stored at offset 8.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/071_struct_ret_mixed.sa.json";
    string asmf = "out/071_struct_ret_mixed.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("call get_mixed"), string::npos);
    ASSERT_NE(asm_text.find("movq %rax,"),     string::npos);
    ASSERT_NE(asm_text.find("movsd %xmm0,"),   string::npos);
    ASSERT_NE(asm_text.find(", 8(%r"),         string::npos);
    ASSERT_EQ(asm_text.find("%xmm1,"),         string::npos);
    ASSERT_EQ(asm_text.find("%xmm1\n"),        string::npos);
}

TEST(codegen, struct_ret_flo64) {
    // {flo64 a; flo32 b; flo32 c;}: the flo64 eightbyte goes back as it is
    // and the two flo32 halves are packed, the struct never built in memory.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/079_struct_ret_flo64.sa.json";
    string asmf = "out/079_struct_ret_flo64.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_EQ(asm_text.find("\tmovsd ("), string::npos);
    ASSERT_EQ(asm_text.find("\tmovss ("), string::npos);
    ASSERT_EQ(asm_text.find("\tmovss 4("), string::npos);
    size_t pack = asm_text.find("unpcklps");
    ASSERT_NE(pack, string::npos);
    ASSERT_EQ(asm_text.find("unpcklps", pack + 1), string::npos);
    // Packed in the result's own register, not through the scratch ones.
    ASSERT_TRUE(regex_search(asm_text, regex("unpcklps %xmm[0-7], %xmm[0-7]\n")));
}

// Another module links to an exported global's slot, never to a private one.
TEST(codegen, export_global) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/080_export_global.sa.json";
    string asmf = "out/080_export_global.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\t.globl _080_export_global.n\n_080_export_global.n:"), string::npos);
    ASSERT_NE(asm_text.find("\t.globl _080_export_global.a\n_080_export_global.a:"), string::npos);
    ASSERT_EQ(asm_text.find(".globl _080_export_global.m"), string::npos);
}

TEST(codegen, struct_ret_memory) {
    // >16 bytes: MEMORY class -- the ret-dest pointer is passed as the hidden
    // first argument; no register-based eightbyte store follows the call.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/072_struct_ret_memory.sa.json";
    string asmf = "out/072_struct_ret_memory.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("movq %rax, %rdi"), string::npos);
    ASSERT_NE(asm_text.find("call get_big"),    string::npos);
    ASSERT_EQ(asm_text.find("%xmm"),            string::npos);
    ASSERT_NE(asm_text.find("call get_big\n\tleave\n"), string::npos);
}

TEST(codegen, struct_ret_int_tail_widths) {
    // Exercises movb/movw/movl store widths for a fractional-size (1/2/4-byte)
    // INTEGER eightbyte, which no glibc function actually returns.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/073_struct_ret_int_tail_widths.sa.json";
    string asmf = "out/073_struct_ret_int_tail_widths.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("call get_tinya"), string::npos);
    ASSERT_NE(asm_text.find("movb %al,"),      string::npos);
    ASSERT_NE(asm_text.find("call get_tinyb"), string::npos);
    ASSERT_NE(asm_text.find("movw %ax,"),      string::npos);
    ASSERT_NE(asm_text.find("call get_tinyc"), string::npos);
    ASSERT_NE(asm_text.find("movl %eax,"),     string::npos);
}

TEST(codegen, func_ref) {
    // A Palan function passed as a C callback (func-ref, e.g. qsort's
    // comparator) lowers to a bare LeaLabel of its own name, same as a string literal.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/074_func_ref.sa.json";
    string asmf = "out/074_func_ref.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("leaq cmp(%rip)"), string::npos);
    ASSERT_NE(asm_text.find("call qsort"), string::npos);
}

TEST(codegen, func_ref_c) {
    // A shared library's function has no fixed offset from a PIE executable.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/084_func_ref_c.sa.json";
    string asmf = "out/084_func_ref_c.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_EQ(countOccurrences(asm_text, "\tmovq puts@GOTPCREL(%rip), "), 6u);
    ASSERT_NE(asm_text.find("\tmovq puts@GOTPCREL(%rip), %rax\n\tmovq %rax, -"), string::npos);  // spilled
    ASSERT_EQ(asm_text.find("leaq puts"), string::npos);
}

TEST(codegen, syscall) {
    // Raw Linux syscall ABI: number in %rax, the syscall argument table
    // (%r10 in 4th position, never %rcx), and the `syscall` instruction.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/075_syscall.sa.json";
    string asmf = "out/075_syscall.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // getpid at the top level: result must survive the later pwrite64/exit_group
    // calls, so it lands in a callee-saved register -- a real copy out of %eax.
    ASSERT_NE(asm_text.find("movl $39, %eax\n\tsyscall\n\tmovl %eax, %"), string::npos);
    // getpid inside get_pid_wrap, whose sole statement returns it directly:
    // the result stays in %eax across both the CallSys result copy and
    // RetPln, eliding both (no "movl %eax, %eax"); it calls nothing, so has no frame.
    ASSERT_NE(asm_text.find("movl $39, %eax\n\tsyscall\n\tret\n"), string::npos);
    // pwrite64: 4 arguments, the 4th in %r10; its result is never read, so
    // no copy is emitted (the dead-dst guard elides it entirely).
    ASSERT_NE(asm_text.find("movl $18, %eax\n\tsyscall\n"), string::npos);
    ASSERT_NE(asm_text.find(", %rsi\n"),  string::npos);
    ASSERT_NE(asm_text.find(", %r10\n"),  string::npos);
    ASSERT_EQ(asm_text.find("%rcx"),      string::npos);
    // exit_group: argument only, no result to copy back.
    ASSERT_NE(asm_text.find("movl $231, %eax\n\tsyscall\n"), string::npos);
    ASSERT_EQ(countOccurrences(asm_text, "\tsyscall\n"),    4u);
    ASSERT_EQ(countOccurrences(asm_text, "\tcall "),        1u);  // get_pid_wrap
}

TEST(codegen, entry) {
    // Palan links no crt startup objects, so the entry object itself must
    // supply __dso_handle and .note.GNU-stack, the ELF/libc glue those objects
    // would otherwise provide.
    cleanTestEnv();
    string asmf = "out/entry.s";

    string err = execTestCommand("palan-codegen --entry app..init --entry app..main -o " + asmf);
    ASSERT_EQ(err, "");

    // Each call reloads argc and argv, which the one before may clobber.
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\t.globl _start\n_start:\n"
                            "\tmovq (%rsp), %rdi\n\tleaq 8(%rsp), %rsi\n\tcall app..init\n"
                            "\tmovq (%rsp), %rdi\n\tleaq 8(%rsp), %rsi\n\tcall app..main\n"
                            "\tmovl $0, %edi\n\tcall exit\n"), string::npos);
    ASSERT_NE(asm_text.find("\t.section .data\n"),         string::npos);
    ASSERT_NE(asm_text.find("\t.globl __dso_handle\n"),    string::npos);
    ASSERT_NE(asm_text.find("\t.hidden __dso_handle\n"),   string::npos);
    ASSERT_NE(asm_text.find("__dso_handle:\n\t.quad 0\n"), string::npos);
    ASSERT_NE(asm_text.find(".note.GNU-stack"),            string::npos);

    ASSERT_EQ(execTestCommand("as " + asmf + " -o out/entry.o"), "");
}

TEST(codegen, entry_usage) {
    cleanTestEnv();
    string usage = "Usage: palan-codegen -e <symbol> -o <file>";
    ASSERT_NE(execTestCommand("palan-codegen --entry app..main").find(usage), string::npos);
    ASSERT_NE(execTestCommand("palan-codegen --entry app..main -o out/entry.s "
                              "../test/testdata/codegen/001_helloworld.sa.json").find(usage), string::npos);
    ASSERT_NE(execTestCommand("palan-codegen --entry app..main -o out/no-such-dir/entry.s")
              .find("Could not open output file"), string::npos);
}

TEST(codegen, module_object_crt_glue) {
    // A module object is the same whichever module is the entry: it must not
    // define _start or __dso_handle (exactly one per link), but
    // .note.GNU-stack stays unconditional.
    cleanTestEnv();
    string asmf = "out/002_module_crt_glue.s";

    string err = run_codegen("../test/testdata/codegen/002_printf_int_literal.sa.json", asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_EQ(asm_text.find("__dso_handle"),    string::npos);
    ASSERT_EQ(asm_text.find("_start"),          string::npos);
    ASSERT_NE(asm_text.find(".note.GNU-stack"), string::npos);
}

TEST(codegen, uint64_float_convert) {
    // SSE converts cover only the signed int64 range, so each direction is
    // lowered into a branch on the top bit / the 2^63 threshold.
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/076_uint64_float_convert.sa.json";
    string asmf = "out/076_uint64_float_convert.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find(".Lu2f0_hi:"), string::npos);
    ASSERT_NE(asm_text.find(".Lu2f1_hi:"), string::npos);
    ASSERT_NE(asm_text.find(".Lf2u2_hi:"), string::npos);
    ASSERT_NE(asm_text.find(".Lf2u3_hi:"), string::npos);
    ASSERT_NE(asm_text.find("cvtsi2sdq"),  string::npos);
    ASSERT_NE(asm_text.find("cvtsi2ssq"),  string::npos);
    ASSERT_NE(asm_text.find("shrq $1"),    string::npos);
    ASSERT_NE(asm_text.find("cvttsd2siq"), string::npos);
    ASSERT_NE(asm_text.find("cvttss2siq"), string::npos);
    ASSERT_NE(asm_text.find("movabsq $-9223372036854775808"), string::npos);
    ASSERT_NE(asm_text.find("xorq"),       string::npos);
}

TEST(codegen, frame_alloc)
{
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/077_frame_alloc.sa.json";
    string asmf = "out/077_frame_alloc.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    // Each `$` variable is its own block in the frame, named directly by its
    // stores and loads, and its address taken where a call needs it.
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\tleaq -24(%rbp), %rdi\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovl %ebx, -24(%rbp)\n\tmovl -24(%rbp), %esi\n"), string::npos);
    // The array written and read at a literal index is not built: its value
    // is forwarded from the store to the load.
    ASSERT_EQ(asm_text.find("leaq -40(%rbp)"), string::npos);
    // The forwarded int16 7 is widened as a constant.
    ASSERT_NE(asm_text.find("\taddl $7, %esi\n"), string::npos);
    ASSERT_NE(asm_text.find("\tleaq -16(%rbp), %rdi\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovq $5, -8(%rbp)\n"), string::npos);
    ASSERT_NE(asm_text.find("call memset"), string::npos);
}

TEST(codegen, global_var)
{
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/078_global.sa.json";
    string asmf = "out/078_global.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // A slot for the scalar global; the `$P` global is its storage.
    ASSERT_NE(asm_text.find(".section .bss._078_global.n,"), string::npos);
    ASSERT_NE(asm_text.find("_078_global.n:\n\t.zero 8"), string::npos);
    ASSERT_NE(asm_text.find("_078_global.p:\n\t.zero 16"), string::npos);
    ASSERT_NE(asm_text.find("\t.section .text._078_global..main,\"ax\",@progbits\n"), string::npos);
    // Every access goes through the label, a C global's as well.
    ASSERT_NE(asm_text.find("leaq _078_global.n(%rip)"), string::npos);
    ASSERT_NE(asm_text.find("leaq _078_global.p(%rip)"), string::npos);
    ASSERT_NE(asm_text.find("leaq optind(%rip)"), string::npos);
}

TEST(codegen, bit_field)
{
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/081_bit_field.sa.json";
    string asmf = "out/081_bit_field.s";

    string err = run_codegen(sa, asmf);
    ASSERT_EQ(err, "");

    string asm_text = readFile(asmf);
    // A store keeps the unit's other bits, a constant shifted into place at
    // compile time; a signed read extends the sign, an unsigned one zeros.
    ASSERT_NE(asm_text.find("\tandq $-249, %rsi\n\torq $232, %rsi\n"), string::npos);
    ASSERT_NE(asm_text.find("sarq $59"), string::npos);
    ASSERT_NE(asm_text.find("shrq $61"), string::npos);
}

// A flo80 stays in memory: the x87 unit loads and stores it around each
// operation, and it is copied 16 bytes at a time.
TEST(codegen, flo80)
{
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/082_flo80.sa.json";
    string asmf = "out/082_flo80.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\t.tfloat 2.5\n"), string::npos);
    // The parameter after seven integers is at the next 16-byte boundary.
    ASSERT_NE(asm_text.find("\tfldt 24(%rsp)\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovdqu %xmm8, 16(%rsp)\n"), string::npos);
    ASSERT_NE(asm_text.find("\tfdivrp %st, %st(1)\n"), string::npos);
    ASSERT_NE(asm_text.find("\tfucomip %st(1), %st\n\tfstp %st(0)\n"), string::npos);
    ASSERT_NE(asm_text.find("\tfchs\n"), string::npos);
    ASSERT_NE(asm_text.find("\tfstpl -16(%rsp)\n"), string::npos);
    // The returned value is taken off the x87 stack.
    ASSERT_NE(asm_text.find("flo80\n\taddq $32, %rsp\n\tfstpt "), string::npos);
}

TEST(codegen, static_data)
{
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/083_static_data.sa.json";
    string asmf = "out/083_static_data.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    // Each in a section of its own, which the linker drops when nothing refers to it.
    ASSERT_NE(asm_text.find("\t.section .data.static_5fdata.a,\"aw\",@progbits\n\t.align 4\n"), string::npos);
    ASSERT_NE(asm_text.find(".a:\n\t.long 1, -2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16\n\t.long 17\n"), string::npos);
    ASSERT_NE(asm_text.find(".b:\n\t.short 1, -2\n"), string::npos);
    ASSERT_NE(asm_text.find(".c:\n\t.byte 1, 255\n"), string::npos);
    ASSERT_NE(asm_text.find(".d:\n\t.quad 18446744073709551615\n"), string::npos);
    ASSERT_NE(asm_text.find(".e:\n\t.float 0.25, -3\n"), string::npos);
    ASSERT_NE(asm_text.find(".f:\n\t.double 1.5\n"), string::npos);
    ASSERT_NE(asm_text.find(".g:\n\t.tfloat 1.25\n\t.zero 6\n\t.tfloat 2\n\t.zero 6\n"), string::npos);
    ASSERT_NE(asm_text.find("\t.section .bss.static_5fdata.z,\"aw\",@nobits\n\t.align 4\nstatic_5fdata.z:\n\t.zero 8\n"), string::npos);
    // A `$` global is its storage: ..init stores no address of it.
    ASSERT_EQ(asm_text.find("static_5fdata.a(%rip), %rdi\n\tmovq"), string::npos);
}

// A function that calls nothing has no frame pointer: its slots are below %rsp
// in the red zone, or above it when they do not fit there. The x87 conversion
// keeps one, for it uses the red zone itself.
TEST(codegen, leaf_frame) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/085_leaf_frame.sa.json";
    string asmf = "out/085_leaf_frame.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("sum.int64:\n\tsubq $152, %rsp\n\tmovq %rbx, 136(%rsp)\n"), string::npos);
    ASSERT_NE(asm_text.find("\taddq $152, %rsp\n\tret\n"), string::npos);
    ASSERT_NE(asm_text.find("widen.int64:\n\tpushq %rbp\n"), string::npos);
}

// A rotation is one instruction, its count in %cl unless constant; an 8-bit
// rotation needs no mask on the count, turning full circles past 8.
TEST(codegen, rotate) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/092_rotate.sa.json";
    string asmf = "out/092_rotate.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\troll %cl, %r10d\n"), string::npos);
    ASSERT_NE(asm_text.find("rr.uint64:\n\tmovq %rdi, %rax\n\trorq $7, %rax\n\tret\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovb %sil, %cl\n\trolb %cl, %r10b\n"), string::npos);
}

TEST(codegen, const_div) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/093_const_div.sa.json";
    string asmf = "out/093_const_div.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("du.uint32:\n\tmovl %edi, %edi\n\tmovabsq $3435973837, %rsi\n\timulq %rsi, %rdi\n\tshrq $35, %rdi\n"), string::npos);
    ASSERT_NE(asm_text.find("dz.uint32:\n\tmovl %edi, %edi\n\tmovabsq $2635249153617166336, %rsi\n\tmovq %rdi, %rax\n\tmulq %rsi\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovslq %edi, %rsi\n\tmovabsq $2454267027, %rdi\n\timulq %rdi, %rsi\n\tsarq $34, %rsi\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmulq %rsi\n\tmovq %rdx, %r8\n\tsubq %r8, %rdi\n\tshrq $1, %rdi\n\taddq %r8, %rdi\n"), string::npos);
    ASSERT_NE(asm_text.find("\timulq %rsi\n\tmovq %rdx, %r8\n\tsarq $2, %r8\n"), string::npos);
    ASSERT_NE(asm_text.find("dp.int32:\n\tmovl %edi, %esi\n\tsarl $31, %esi\n\tshrl $29, %esi\n"), string::npos);
    ASSERT_NE(asm_text.find("\tcltd\n\tidivl %esi\n"), string::npos);
}

TEST(codegen, index_arith) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/094_index_arith.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/094_index_arith.s"), "");
    string asm_text = readFile("out/094_index_arith.s");
    ASSERT_NE(asm_text.find("\tmovslq %esi, %r8\n\tmovl -4(%rdi, %r8, 4), %esi\n\tmovl %esi, %eax\n\taddl 8(%rdi, %r8, 4), %eax\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovq 24(%rdi, %rsi, 8), %rax\n"), string::npos);
    ASSERT_NE(asm_text.find("wrap.Rint32.uint32:\n\tsubl $1, %esi\n\tmovl (%rdi, %rsi, 4), %eax\n"), string::npos);
    ASSERT_NE(asm_text.find("\tcall alarm\n\tmovl %eax, %esi\n\tmovl (%rbx, %rsi, 4), %eax\n"), string::npos);
    // A debug build leaves the loop as written.
    ASSERT_NE(asm_text.find("\timulq %rdx, %rbx\n\taddq %r9, %rbx\n\taddq (%rdi, %rbx, 8), %r8\n"), string::npos);

    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/094_release.s"), "");
    asm_text = readFile("out/094_release.s");
    // A release build starts functions and loops at cache-line boundaries.
    ASSERT_NE(asm_text.find("\t.p2align 6\n_094_index_arith..prev.Rint32.int32:\n"), string::npos);
    ASSERT_EQ(asm_text.find("\t.p2align 4\n"), string::npos);
    ASSERT_NE(asm_text.find("\tleaq (%rdi, %rsi, 8), %rbx\n\t.p2align 6\n.Lwhile1_body:\n\taddq $1, %r9\n\taddq (%rbx, %r9, 8), %r8\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovslq %esi, %rbx\n\tleaq (%rdi, %rbx, 4), %rsi\n\t.p2align 6\n.Lwhile3_body:\n\taddl $1, %r9d\n\tmovslq %r9d, %rdi\n\taddl (%rsi, %rdi, 4), %r8d\n"), string::npos);
}

TEST(codegen, carry_store) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/096_carry_store.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/096_carry_store.s"), "");
    string asm_text = readFile("out/096_carry_store.s");
    // A debug build loads the element again.
    ASSERT_NE(asm_text.find("\tmovl -4(%rsi, %r9, 4), %ecx\n\taddl -4(%rdi, %r9, 4), %ecx\n\tmovl %ecx, (%rsi, %r9, 4)\n"), string::npos);

    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/096_release.s"), "");
    asm_text = readFile("out/096_release.s");
    // Loaded once before the loop, then carried from the store.
    ASSERT_NE(asm_text.find("\tleal 1(%r8), %r9d\n\tmovslq %r9d, %rcx\n\tmovl -4(%rsi, %rcx, 4), %r9d\n\t.p2align 6\n.Lwhile1_body:\n"
                            "\taddl $1, %r8d\n\tmovslq %r8d, %rcx\n\tmovl %r9d, %ebx\n\taddl -4(%rdi, %rcx, 4), %ebx\n"
                            "\tmovl %ebx, (%rsi, %rcx, 4)\n\tmovl %ebx, %r9d\n"), string::npos);
    // Not where the store is skipped in some iterations.
    ASSERT_NE(asm_text.find("\tmovl -4(%rsi, %r9, 4), %ecx\n\taddl -4(%rdi, %r9, 4), %ecx\n"), string::npos);
}

TEST(codegen, frame_elems) {
    cleanTestEnv();
    ASSERT_EQ(run_codegen("../test/testdata/codegen/097_frame_elems.sa.json", "out/097_frame_elems.s"), "");
    string asm_text = readFile("out/097_frame_elems.s");
    EXPECT_NE(asm_text.find("\tcall memset\n\taddl $3, -48(%rbp, %rbx, 4)\n\tmovl -48(%rbp, %rbx, 4), %esi\n"
                            "\tmovl %esi, -44(%rbp, %r12, 4)\n\tmovl -48(%rbp, %r12, 4), %eax\n"), string::npos);
    EXPECT_NE(asm_text.find("\tleaq -72(%rsp), %r10\n\timulq $16, %rdi, %r11\n\tmovdqu (%r10, %r11, 1), %xmm8\n"), string::npos);
}

TEST(codegen, loop_reload) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/098_loop_reload.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/098_loop_reload.s"), "");
    string asm_text = readFile("out/098_loop_reload.s");
    // A debug build leaves the loop as written.
    EXPECT_NE(asm_text.find("\taddq $1, %rsi\n\tmovq 8(%rsp), %r10\n\tmovq (%r10, %rsi, 8), %r8\n"), string::npos);

    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/098_release.s"), "");
    asm_text = readFile("out/098_release.s");
    // A load from a base kept over the loop is read where its reader is.
    EXPECT_NE(asm_text.find("\tmovq 8(%rsp), %rcx\n\tmovq 16(%rsp), %rdx\n\t.p2align 6\n.Lwhile1_body:\n"
                            "\taddq $1, %rsi\n\tmovq (%rcx, %rsi, 8), %r8\n\timulq (%rdx, %rsi, 8), %r8\n"), string::npos);
    EXPECT_NE(asm_text.find("\tmovq 8(%rsp), %rdx\n\t.p2align 6\n.Lwhile5_body:\n\taddq $1, %rcx\n\tleaq (%rdx, %rcx), %r12\n"), string::npos);
    EXPECT_NE(asm_text.find("\tmovq 8(%rsp), %rcx\n\taddq $1, %rcx\n\tmovq %rcx, 8(%rsp)\n"), string::npos);
    // Stored after the loop only when read there.
    EXPECT_NE(asm_text.find(".Lwhile7_end:\n\tmovq %rdx, 8(%rsp)\n"), string::npos);
    EXPECT_NE(asm_text.find(".Lwhile9_end:\n.Lif8_end:\n"), string::npos);
    // A result only moved into a kept value is computed in its register.
    EXPECT_NE(asm_text.find("\tmovl %r14d, %r9d\n\tandq %r8, %r9\n"), string::npos);
}

TEST(codegen, instr_select) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/095_instr_select.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/095_instr_select.s"), "");
    string asm_text = readFile("out/095_instr_select.s");
    ASSERT_NE(asm_text.find("even.int64:\n\ttestq $1, %rdi\n\tjne"), string::npos);
    ASSERT_NE(asm_text.find("\ttestl %r8d, %r8d\n\tje"), string::npos);
    ASSERT_NE(asm_text.find("step.int64:\n\tleaq (%rdi, %rdi, 2), %rdi\n\tleaq 1(%rdi), %rax\n"), string::npos);
    ASSERT_NE(asm_text.find("sum3.int32.int32:\n\tleal (%rdi, %rsi), %eax\n"), string::npos);
    ASSERT_NE(asm_text.find("negate.int32:\n\tmovl %edi, %eax\n\tnegl %eax\n"), string::npos);
    ASSERT_NE(asm_text.find("mix.uint32.uint32:\n\txorl %esi, %edi\n\timull $16777619, %edi\n\tmovl %edi, %eax\n"), string::npos);
    ASSERT_NE(asm_text.find("\tcall _095_instr_select..twice.uint64\n\taddq %rax, %rbx\n"), string::npos);
    ASSERT_NE(asm_text.find("direct.Rint32.uint32:\n\tmovl %esi, %esi\n"), string::npos);
    // while true tests nothing; the if's break is its jump negated.
    ASSERT_NE(asm_text.find("\tmovl (%rdi, %rsi, 4), %r8d\n\ttestl %r8d, %r8d\n\tje .Lwhile4_end\n"), string::npos);
    ASSERT_NE(asm_text.find(".Lwhile4_start:\n\tjmp .Lwhile4_body\n"), string::npos);
    ASSERT_NE(asm_text.find("addto.Wint32.int64.int32:\n\taddl %edx, (%rdi, %rsi, 4)\n"), string::npos);
    ASSERT_NE(asm_text.find("subfrom.Wint64.int64.int64:\n\tsubq %rdx, (%rdi, %rsi, 8)\n"), string::npos);
    ASSERT_NE(asm_text.find("\taddq $5, (%rdi)\n\torl $8, 8(%rdi)\n"), string::npos);
    ASSERT_NE(asm_text.find("half.int32:\n\txorps %xmm0, %xmm0\n\tcvtsi2sdl %edi, %xmm0\n"), string::npos);
    ASSERT_NE(asm_text.find("\txorps %xmm2, %xmm2\n\tsqrtsd %xmm1, %xmm2\n"), string::npos);
    ASSERT_NE(asm_text.find("byteAt.Ruint8.int64:\n\tmovzbl (%rdi, %rsi, 1), %eax\n"), string::npos);
    ASSERT_NE(asm_text.find("shortAt.Rint16.int64:\n\tmovzwl (%rdi, %rsi, 2), %eax\n"), string::npos);
}

// fabs and sqrt become instructions. Only a square root that is NaN calls the
// function, out of line, keeping a value that lives past it.
TEST(codegen, math_instructions) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/086_math_instructions.sa.json";
    string asmf = "out/086_math_instructions.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("len.flo32.flo32:\n\tmulss"), string::npos);
    ASSERT_NE(asm_text.find("\tsqrtss %xmm0, %xmm1\n\tucomiss %xmm1, %xmm1\n\tjp .Lsqrt0\n.Lsqrt0_back:\n"), string::npos);
    ASSERT_NE(asm_text.find(".Lsqrt0:\n\tsubq $24, %rsp\n\tcall sqrtf\n"), string::npos);
    ASSERT_NE(asm_text.find("\tmovsd %xmm2, 0(%rsp)\n\tmovaps %xmm1, %xmm0\n\tcall sqrt\n\tmovsd 0(%rsp), %xmm2\n"), string::npos);
    // A float copied between registers writes the whole register, not waiting for its last value.
    ASSERT_FALSE(std::regex_search(asm_text, std::regex("\tmovs[sd] %xmm[0-9]+, %xmm")));
    // Below a frame pointer %rsp is on a 16-byte boundary already.
    ASSERT_NE(asm_text.find(".Lsqrt2:\n\tsubq $16, %rsp\n\tmovsd %xmm0, 0(%rsp)\n"), string::npos);
    ASSERT_NE(asm_text.find("\tandpd .LCabs64(%rip), %xmm2\n"), string::npos);
    ASSERT_NE(asm_text.find("\tandps .LCabs32(%rip), %xmm3\n"), string::npos);
    ASSERT_NE(asm_text.find("\t.p2align 4\n.LCabs32:\n"), string::npos);
    ASSERT_EQ(asm_text.find("call fabs"), string::npos);
}

// A comparison only a branch reads jumps on its flags. Unordered floats take
// the false branch: '<' is '>' swapped, and equality also needs PF clear.
TEST(codegen, cmp_jmp) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/088_cmp_jmp.sa.json";
    string asmf = "out/088_cmp_jmp.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    EXPECT_EQ(asm_text.find("set"), string::npos);
    EXPECT_NE(asm_text.find("\tcmpl %esi, %edi\n\tjne .Lif0_end\n"), string::npos);
    EXPECT_NE(asm_text.find("\tcmpl %esi, %edi\n\tjl .Lif1_end\n"), string::npos);
    EXPECT_NE(asm_text.find("\tjl .Llor3_skip\n"), string::npos);
    EXPECT_NE(asm_text.find("\tjge .Lif2_end\n"), string::npos);
    EXPECT_NE(asm_text.find("\tucomisd %xmm1, %xmm0\n\tjne .Lif4_end\n\tjp .Lif4_end\n"), string::npos);
    EXPECT_NE(asm_text.find("\tucomisd %xmm1, %xmm0\n\tjp 1f\n\tje .Lif5_end\n1:\n"), string::npos);
    EXPECT_NE(asm_text.find("\tucomisd %xmm0, %xmm1\n\tjbe .Lif6_end\n"), string::npos);
}

// An element at a literal index is at a constant offset: no index register,
// no multiply, and the offset folds into the access with the field's.
TEST(codegen, literal_index) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/089_literal_index.sa.json";
    string asmf = "out/089_literal_index.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    EXPECT_EQ(asm_text.find("imulq"), string::npos);
    EXPECT_FALSE(regex_search(asm_text, regex("\\(%r\\w+, %r")));  // no indexed address
    EXPECT_NE(asm_text.find("\tmovl $9, 8(%rdi)\n"), string::npos);
    EXPECT_EQ(asm_text.find("leaq"), string::npos);
    EXPECT_NE(asm_text.find("\tmovss %xmm8, 16(%rsi)\n"), string::npos);
    EXPECT_NE(asm_text.find("\tmovss %xmm8, 12(%rsi)\n"), string::npos);
    EXPECT_NE(asm_text.find("\tmovl 4(%rdi), %eax\n"), string::npos);
    EXPECT_NE(asm_text.find("\tmovss 28(%rdi), %xmm0\n"), string::npos);
}

// A struct copy of up to 256 bytes is made of 16-byte moves; a larger one
// stays a call.
TEST(codegen, struct_copy) {
    cleanTestEnv();
    string sa   = "../test/testdata/codegen/087_struct_copy.sa.json";
    string asmf = "out/087_struct_copy.s";
    ASSERT_EQ(run_codegen(sa, asmf), "");
    string asm_text = readFile(asmf);
    ASSERT_NE(asm_text.find("\tmovdqu (%rdi), %xmm0\n\tmovdqu %xmm0, -40(%rsp)\n\tmovdqu 16(%rdi), %xmm0\n\tmovdqu %xmm0, -24(%rsp)\n"), string::npos);
    ASSERT_NE(asm_text.find("\tleaq -264(%rbp), %rsi\n\tmovq $264, %rdx\n"), string::npos);
    ASSERT_NE(asm_text.find("\tcall memcpy\n\tmovq -8(%rbp), %rax\n"), string::npos);
}

// With --inline, small functions and those called once are expanded; a
// recursive one stays a call.
TEST(codegen, moved_into) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/099_moved_into.sa.json";
    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/099_release.s"), "");
    string asm_text = readFile("out/099_release.s");
    EXPECT_NE(asm_text.find("\tmovaps %xmm0, %xmm2\n\tdivsd %xmm1, %xmm2\n\taddsd %xmm2, %xmm1\n\tmulsd .LF2(%rip), %xmm1\n"), string::npos);
    EXPECT_NE(asm_text.find("\tmulsd (%rsi, %r9, 8), %xmm1\n\taddsd %xmm1, %xmm0\n"), string::npos);
    // Both products are read only by the sum moved into g: only the later one takes g's register.
    EXPECT_NE(asm_text.find("\tmovq %rdi, %rcx\n\timulq %r9, %rcx\n\tmovq %rdx, %r8\n\timulq %r9, %r8\n\taddq %rcx, %r8\n"), string::npos);
}

TEST(codegen, unsigned_div) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/102_unsigned_div.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/102_unsigned_div.s"), "");
    string asm_text = readFile("out/102_unsigned_div.s");
    // Counting down to 1, and up to an unknown bound, i + 1 is at least 1.
    EXPECT_NE(asm_text.find("\tleaq 1(%r8), %rcx\n\tmovq %r9, %rax\n\txorl %edx, %edx\n\tdivq %rcx\n"), string::npos);
    EXPECT_NE(asm_text.find("\tleaq 1(%r9), %rbx\n\tmovq %rcx, %rax\n\txorl %edx, %edx\n\tdivq %rbx\n"), string::npos);
    EXPECT_NE(asm_text.find("\tcqto\n\tidivq %r8\n"), string::npos);
}

TEST(codegen, unused_decl) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/101_unused_decl.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/101_unused_decl.s"), "");
    string asm_text = readFile("out/101_unused_decl.s");
    // Only rbx is saved there: the variables nothing reads take no slot.
    EXPECT_NE(asm_text.find("\tsubq $16, %rsp\n\tmovq %rbx, -8(%rbp)\n"), string::npos);
}

TEST(codegen, doubling) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/100_doubling.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/100_doubling.s"), "");
    string asm_text = readFile("out/100_doubling.s");
    EXPECT_NE(asm_text.find("\tmovaps %xmm0, %xmm2\n\taddsd %xmm0, %xmm2\n\taddss %xmm1, %xmm1\n"), string::npos);
    // A variable that may hold another value is multiplied.
    EXPECT_NE(asm_text.find("\tmulsd %xmm0, %xmm3\n"), string::npos);
}

TEST(codegen, inline_calls) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/090_inline.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/090_plain.s"), "");
    string plain = readFile("out/090_plain.s");
    EXPECT_NE(plain.find("call _090_inline..twice.int32"), string::npos);

    string err = execTestCommand("palan-codegen --inline " + sa + " -o out/090_inline.s");
    ASSERT_EQ(err, "");
    ASSERT_EQ(execTestCommand("as out/090_inline.s -o out/090_inline.o"), "");
    string asm_text = readFile("out/090_inline.s");
    EXPECT_EQ(asm_text.find("call _090_inline..twice"), string::npos);
    EXPECT_EQ(asm_text.find("call _090_inline..add"), string::npos);
    EXPECT_EQ(asm_text.find("_090_inline..sign.int32:"), string::npos);
    EXPECT_NE(asm_text.find("_090_inline..twice.int32:"), string::npos);
    EXPECT_EQ(countOccurrences(asm_text, "call _090_inline..fact.int32"), 2u);
}

// A release build returns from fact's base case before building the frame.
TEST(codegen, quick_exit_before_frame) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/090_inline.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/090_debug.s"), "");
    EXPECT_NE(readFile("out/090_debug.s").find("_090_inline..fact.int32:\n\tpushq %rbp\n"), string::npos);
    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/090_release.s"), "");
    ASSERT_EQ(execTestCommand("as out/090_release.s -o out/090_release.o"), "");
    EXPECT_NE(readFile("out/090_release.s").find("_090_inline..fact.int32:\n\tcmpl $1, %edi\n\tjg .Lif2_end\n"
        "\tmovl $1, %eax\n\tret\n.Lif2_end:\n\tpushq %rbx\n"), string::npos);
    // Its frame holds only the saved register: no frame pointer.
    EXPECT_NE(readFile("out/090_release.s").find("\tpopq %rbx\n\tret\n"), string::npos);
}

// --inline-from gives another module's sa.json, opened only when a call reaches that module.
TEST(codegen, inline_from) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/091_inline_from.sa.json";
    string from = " --inline-from _090_inline=../test/testdata/codegen/090_inline.sa.json";
    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/091_inline_from.s"), "");
    EXPECT_NE(readFile("out/091_inline_from.s").find("call _090_inline..twice"), string::npos);
    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + from + " -o out/091_inline_from.s"
                              " --inline-out out/091_inline_from.inline.json"), "");
    EXPECT_EQ(readFile("out/091_inline_from.s").find("call _090_inline..twice"), string::npos);

    EXPECT_EQ(execTestCommand("palan-codegen --inline " + sa + " --inline-from _099_unreached=none.sa.json"
                              " -o out/091_inline_from.s"), "");
    EXPECT_NE(execTestCommand("palan-codegen --inline " + sa + " --inline-from _090_inline=none.sa.json"
                              " -o out/091_inline_from.s").find("Could not open file 'none.sa.json'"), string::npos);
    EXPECT_NE(execTestCommand("palan-codegen --inline " + sa + " --inline-from _090_inline"
                              " -o out/091_inline_from.s").find("Usage: palan-codegen --inline-from"), string::npos);
    EXPECT_NE(execTestCommand("palan-codegen --inline " + sa + " -o out/091_inline_from.s"
                              " --inline-out out/no-such-dir/x.json").find("Could not open output file"), string::npos);
}

// Each range takes a subtraction for a lowest byte above 0 and one for a
// highest above it; the pack left at the end is loaded out of the loop's way.
TEST(codegen, pack_for) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/103_pack_for.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/103_pack_for.s"), "");
    string asm_text = readFile("out/103_pack_for.s");
    EXPECT_NE(asm_text.find("\tjl .Lpack0\n\tmovdqu (%rdi, %r9, 1), %xmm0\n.Lpack0_back:\n"
        "\tmovdqa %xmm0, %xmm8\n\tpsubusb .LCbytes32(%rip), %xmm8\n"
        "\tmovdqa %xmm0, %xmm9\n\tpsubb .LCbytes65(%rip), %xmm9\n\tpsubusb .LCbytes25(%rip), %xmm9\n\tpminub %xmm9, %xmm8\n"
        "\tmovdqa %xmm0, %xmm9\n\tpsubb .LCbytes58(%rip), %xmm9\n\tpminub %xmm9, %xmm8\n"
        "\tpxor %xmm9, %xmm9\n\tpcmpeqb %xmm9, %xmm8\n\tpmovmskb %xmm8, %eax\n\tbtsq "), string::npos);
    EXPECT_GT(asm_text.find("\n.Lpack0:\n"), asm_text.find("\tret\n"));
    EXPECT_NE(asm_text.find("\t.p2align 4\n.LCbytes25:\n\t.fill 16, 1, 25\n"), string::npos);
}

// A release build goes over the whole packs first, computing no count.
TEST(codegen, pack_for_whole) {
    cleanTestEnv();
    for (string cpu : {"x86-64", "x86-64-v2"}) {
        ASSERT_EQ(execTestCommand("palan-codegen --inline --cpu " + cpu + " ../test/testdata/codegen/103_pack_for.sa.json -o out/103_whole.s"), "");
        string asm_text = readFile("out/103_whole.s");
        size_t whole = asm_text.find("_body_whole:\n");
        ASSERT_NE(whole, string::npos);
        string loop = asm_text.substr(whole, asm_text.find("_start_whole:\n") - whole);
        EXPECT_NE(loop.find("\tmovdqu ("), string::npos) << loop;
        EXPECT_EQ(loop.find("\tcmov"), string::npos) << loop;
        EXPECT_EQ(loop.find("\tjl .Lpack"), string::npos) << loop;
    }
}

// With SSE4.2 one instruction takes the ranges as they are; it gives 16 for none, not the count.
TEST(codegen, pack_for_sse42) {
    cleanTestEnv();
    ASSERT_EQ(execTestCommand("palan-codegen --cpu x86-64-v2 ../test/testdata/codegen/103_pack_for.sa.json -o out/103_v2.s"), "");
    string asm_text = readFile("out/103_v2.s");
    EXPECT_NE(asm_text.find("\tmovdqa .LCranges0(%rip), %xmm8\n\tmovl $6, %eax\n"), string::npos);
    size_t search = asm_text.find("\tpcmpestri $4, %xmm0, %xmm8\n\tcmovncq ");
    ASSERT_NE(search, string::npos);
    EXPECT_NE(asm_text.find(", %rcx\n", search), string::npos);
    EXPECT_NE(asm_text.find("\t.p2align 4\n.LCranges0:\n\t.byte 0, 32\n\t.byte 65, 90\n\t.byte 58, 58\n\t.fill 10, 1, 0\n"), string::npos);
    EXPECT_EQ(asm_text.find("psubusb"), string::npos);
}

// What SSE2 has no instruction for is made of several; both levels compare
// unsigned integers with the highest bit flipped.
TEST(codegen, pack_compare) {
    cleanTestEnv();
    for (string cpu : {"x86-64", "x86-64-v2"}) {
        ASSERT_EQ(execTestCommand("palan-codegen --inline --cpu " + cpu + " ../test/testdata/codegen/106_pack_compare.sa.json -o out/106.s"), "");
        string asm_text = readFile("out/106.s");
        bool v2 = cpu == "x86-64-v2";
        EXPECT_EQ(asm_text.find("\tpmulld ") != string::npos, v2) << cpu;
        EXPECT_EQ(asm_text.find("\tpmuludq ") == string::npos, v2) << cpu;
        EXPECT_NE(asm_text.find("\tpxor .LCsign32(%rip), %xmm8\n\tpxor .LCsign32(%rip), %xmm9\n\tpcmpgtd %xmm9, %xmm8\n"), string::npos);
        // The place is of 4 elements, looked for only once there is one.
        EXPECT_NE(asm_text.find("\ttestl %eax, %eax\n\tje "), string::npos);
        EXPECT_NE(asm_text.find("\tmovmskps %xmm3, %eax\n\tbtsl $4, %eax\n"), string::npos);
    }
}

// The whole packs are loaded, computed and stored with nothing in between; a short
// one is stored in pieces, none past its elements.
TEST(codegen, pack_store) {
    cleanTestEnv();
    ASSERT_EQ(execTestCommand("palan-codegen --inline --cpu x86-64-v2 ../test/testdata/codegen/107_pack_store.sa.json -o out/107.s"), "");
    string asm_text = readFile("out/107.s");
    EXPECT_NE(asm_text.find(", 4), %xmm1\n\tmovdqu (%r"), string::npos);
    EXPECT_NE(asm_text.find("\tpmulld %xmm0, %xmm2\n\tpaddd %xmm2, %xmm1\n\tmovdqu %xmm1, (%r"), string::npos);
    EXPECT_NE(asm_text.find("\tmovq %xmm8, (%r10)\n\tpsrldq $8, %xmm8\n\taddq $8, %r10\n"), string::npos);
    EXPECT_NE(asm_text.find("\ttestl $1, %r11d\n\tje "), string::npos);
    EXPECT_NE(asm_text.find("\tmovb %al, (%r10)\n"), string::npos);
    // Nothing is loaded for elements that are only written.
    size_t fill = asm_text.find("st..fill");
    ASSERT_NE(fill, string::npos);
    EXPECT_EQ(asm_text.find("\tmovdqu (", fill), string::npos);
    // The float constant is made a pack of before the loop.
    size_t body = asm_text.find("_body_whole:", fill);
    EXPECT_LT(asm_text.find("\tmovsd .LF0(%rip)", fill), body);
    EXPECT_GT(asm_text.find("\tmovsd .LF0(%rip)", body), asm_text.find("_start_whole:", body));
}

// A sum's variable stays in one register, to which the whole packs are added.
TEST(codegen, pack_sum) {
    cleanTestEnv();
    ASSERT_EQ(execTestCommand("palan-codegen --inline ../test/testdata/codegen/105_pack_sum.sa.json -o out/105_pack_sum.s"), "");
    string asm_text = readFile("out/105_pack_sum.s");
    size_t whole = asm_text.find("_body_whole:\n");
    ASSERT_NE(whole, string::npos);
    string loop = asm_text.substr(whole, asm_text.find("_start_whole:\n") - whole);
    EXPECT_NE(loop.find(", 4), %xmm1\n\tpaddd %xmm1, %xmm0\n\taddq $4, "), string::npos) << loop;
    EXPECT_NE(asm_text.find("\tpshufd $0xee, %xmm0, %xmm8\n\tpaddd %xmm0, %xmm8\n"
        "\tpshufd $0x55, %xmm8, %xmm9\n\tpaddd %xmm9, %xmm8\n\tmovd %xmm8, %eax\n"), string::npos);
}

// Integers are added in 64 bits: bytes by one instruction, others widened first.
TEST(codegen, pack_sum_wide) {
    cleanTestEnv();
    const string half = "\tpshufd $0xee, %xmm0, %xmm9\n", add = "\tpaddq %xmm9, %xmm8\n",
        up = "\tpshufd $0xee, %xmm8, %xmm9\n" + add;
    for (string cpu : {"x86-64", "x86-64-v2"}) {
        ASSERT_EQ(execTestCommand("palan-codegen --cpu " + cpu + " ../test/testdata/codegen/108_pack_sum_wide.sa.json -o out/108.s"), "");
        string asm_text = readFile("out/108.s");
        EXPECT_NE(asm_text.find("\tpxor %xmm8, %xmm8\n\tpsadbw %xmm0, %xmm8\n" + up + "\tmovq %xmm8, "), string::npos) << cpu;
        const string split = "\tmovdqa %xmm8, %xmm9\n\tpsrlq $32, %xmm8\n\tpsllq $32, %xmm9\n\tpsrlq $32, %xmm9\n" + add + up;
        // Without pmovsxdq, 2^31 is added to each element and four times that taken off.
        string with = cpu == "x86-64"
            ? "\tmovdqa %xmm0, %xmm8\n\tpxor .LCsign32(%rip), %xmm8\n" + split
                + "\tmovabsq $-8589934592, %rax\n\tmovq %rax, %xmm9\n" + add
            : "\tpmovsxdq %xmm0, %xmm8\n" + half + "\tpmovsxdq %xmm9, %xmm9\n" + add + up;
        string without = cpu == "x86-64" ? "\tmovdqa %xmm0, %xmm8\n" + split
            : "\tpmovzxdq %xmm0, %xmm8\n" + half + "\tpmovzxdq %xmm9, %xmm9\n" + add + up;
        EXPECT_NE(asm_text.find(with + "\tmovq %xmm8, %rax\n"), string::npos) << cpu;
        EXPECT_NE(asm_text.find(without + "\tmovq %xmm8, %rax\n"), string::npos) << cpu;
    }
}

// An order is asked for with the lower of two bytes, '< 32' as '<= 31'; a value
// that is not a constant is repeated in a register, once and before the loop when inlining,
// where the whole packs have a loop of their own.
TEST(codegen, pack_mask) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/104_pack_mask.sa.json";
    ASSERT_EQ(run_codegen(sa, "out/104_pack_mask.s"), "");
    string asm_text = readFile("out/104_pack_mask.s");
    EXPECT_NE(asm_text.find("\tmovdqa %xmm0, %xmm1\n\tpcmpeqb .LCbytes13(%rip), %xmm1\n"
        "\tmovdqa %xmm0, %xmm2\n\tpminub .LCbytes31(%rip), %xmm2\n\tpcmpeqb %xmm0, %xmm2\n"
        "\tpor %xmm2, %xmm1\n\tpmovmskb %xmm1, %eax\n\tbtsq "), string::npos);
    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/104_pack_mask.s"), "");
    asm_text = readFile("out/104_pack_mask.s");
    size_t whole = asm_text.find("\tpshuflw $0, "), rest = asm_text.find("\tpshuflw $0, ", whole + 1);
    ASSERT_NE(rest, string::npos);
    EXPECT_LT(whole, asm_text.find("Lwhile3_body_whole:\n"));
    EXPECT_LT(rest, asm_text.find("Lwhile3_body:\n"));
    EXPECT_EQ(asm_text.find("\tpshuflw $0, ", rest + 1), string::npos);
}

TEST(codegen, loop_entry) {
    cleanTestEnv();
    string sa = "../test/testdata/codegen/109_loop_entry.sa.json";
    ASSERT_EQ(execTestCommand("palan-codegen --inline " + sa + " -o out/109_release.s"), "");
    string asm_text = readFile("out/109_release.s");
    // The outer loop: out on the opposite condition, else into the body.
    EXPECT_NE(asm_text.find("\tjle .Lwhile0_end\n\t.p2align 4,,10\n.Lwhile0_body:\n"), string::npos);
    // The one inside is jumped to.
    EXPECT_NE(asm_text.find("\tjl .Lwhile1_body\n\tjmp .Lwhile1_end\n\t.p2align 6\n.Lwhile1_body:\n"), string::npos);
    // A counted outer loop keeps the boundary.
    EXPECT_NE(asm_text.find("\t.p2align 6\n.Lwhile3_body:\n"), string::npos);

    ASSERT_EQ(run_codegen(sa, "out/109_loop_entry.s"), "");
    asm_text = readFile("out/109_loop_entry.s");
    EXPECT_NE(asm_text.find("\tjle .Lwhile0_end\n\t.p2align 4,,10\n.Lwhile0_body:\n"), string::npos);
    EXPECT_NE(asm_text.find("\t.p2align 4\n.Lwhile3_body:\n"), string::npos);
}
