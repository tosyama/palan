/// palan build manager tests
///
/// @file basicTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include <fstream>
#include "../test-base/testBase.h"
#include "buildMgrTestUtil.h"

using namespace std;

TEST(build_mgr, helloworld) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/001_helloworld.pa");
	ASSERT_EQ(output, "Hello World!\n");
}

TEST(build_mgr, str_lit_bytes) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/401_str_lit_bytes.pa");
	ASSERT_EQ(output, "78 ff 79 00 7a 3\n5c 22 09 0d 01 e2 82 ac ff c3 a9 11\n");
}

TEST(build_mgr, code_point_literal) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/404_code_point_literal.pa");
	ASSERT_EQ(output, "233 128512 8364\n\xE2\x82\xAC\xC3\xA9 3\n");
}

TEST(build_mgr, pie) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan -o out/hello ../test/testdata/build-mgr/001_helloworld.pa"), "");
	ifstream f("out/hello", ios::binary);
	unsigned char hdr[18] = {};
	f.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
	EXPECT_EQ(hdr[16] | hdr[17] << 8, 3);	// e_type ET_DYN
	EXPECT_EQ(execTestCommand("out/hello"), "Hello World!\n");
}

TEST(build_mgr, explicit_target) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan --target x86_64-linux-gnu ../test/testdata/build-mgr/001_helloworld.pa");
	ASSERT_EQ(output, "Hello World!\n");
}

TEST(build_mgr, basic_expr) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/101_basic_expr.pa");
	ASSERT_EQ(output, "10\n30\n10\n100\n42\n100 100 50 50\n7\n1 1 0\n0 0 1\n");
}

TEST(build_mgr, func_def) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/102_func_def.pa");
	ASSERT_EQ(output, "7\n42\n15\n16\n99\n3 5\n5 10\n3 5\nhello\n3 5\n");
}

TEST(build_mgr, block) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/103_block.pa");
	ASSERT_EQ(output, "10 20\n10\n6\nhello from block\n14\n1 2 3\n1 2\n1\n");
}

TEST(build_mgr, const_decl_basic) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/104_const_decl_basic.pa");
	ASSERT_EQ(output, "100\n101\nhello\n");
}

TEST(build_mgr, const_list) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/521_const_list.pa");
	ASSERT_EQ(output, "640 480 2\n3\n");
}

TEST(build_mgr, fibonacci) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/006_fibonacci.pa");
	ASSERT_EQ(output, "55\n");
}

TEST(build_mgr, abs_gcd_lcm) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/007_abs_gcd_lcm.pa");
	ASSERT_EQ(output, "abs=42 gcd=4 lcm=12 abs=7 gcd=6 lcm=30\n");
}

TEST(build_mgr, register_spill) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/008_register_spill.pa");
	// Sub/Mul/Neg/Cmp dst spilled to stack when all callee-saved regs exhausted
	ASSERT_EQ(output, "12\n26\n2\n9\n");
}

TEST(build_mgr, seven_param_palan_func) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/009_seven_param_palan_func.pa");
	// 7th param passes on stack (RegAlloc lines 94, 155-158; X86CodeGen stack-arg path)
	ASSERT_EQ(output, "28\n");
}

TEST(build_mgr, divmod_rdx_conflict) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/010_divmod_rdx_conflict.pa");
	// vreg desired for %rdx whose live range spans a Div → conflict → callee-saved (RegAlloc lines 252-254)
	ASSERT_EQ(output, "17\n");
}

TEST(build_mgr, param_loop_call_arg) {
	cleanTestEnv();
	// Parameter n is used only as call arg inside loop (not Cmp operand), so
	// only the loop extension of its live range makes it cross the call.
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/014_param_loop_call_arg.pa");
	ASSERT_EQ(output, "42\n42\n42\n");
}

TEST(build_mgr, loop_live_range) {
	// Values defined before a loop must stay live until its backward jump:
	// a spilled param's stack slot and a call-arg-only local were both
	// clobbered on the second iteration.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/210_loop_live_range.pa");
	ASSERT_EQ(output, "f=60\nf=60\nf=60\nk=7\nk=7\nk=7\n");
}

TEST(build_mgr, rdx_divmod_conflict) {
	cleanTestEnv();
	// r (CallPln result, desired %rdx) spans a Div before use as 3rd printf arg;
	// without the conflict check idivq would clobber %rdx, giving "3 1" not "3 10".
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/015_rdx_divmod_conflict.pa");
	ASSERT_EQ(output, "3 10\n");
}

TEST(build_mgr, collatz) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/012_collatz.pa");
	ASSERT_EQ(output, "collatz(27) = 111\ncollatz(871) = 178\n");
}

TEST(build_mgr, fizzbuzz) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/013_fizzbuzz.pa");
	ASSERT_EQ(output, "1\n2\nFizz\n4\nBuzz\nFizz\n7\n8\nFizz\nBuzz\n11\nFizz\n13\n14\nFizzBuzz\n16\n17\nFizz\n19\nBuzz\n");
}

TEST(build_mgr, narrow_types) {
	cleanTestEnv();
	// Covers: var-decl without init, int8/int16 arithmetic (add/sub/mul/neg/cmp),
	// named single-return function with explicit bare return.
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/017_narrow_types.pa");
	ASSERT_EQ(output, "0\n13 7 -3 0\n107 93 700 -7 0\n42\n");
}

TEST(build_mgr, print_primes) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/016_print_primes.pa");
	ASSERT_EQ(output, "2\n3\n5\n7\n11\n13\n17\n19\n---\n1\n2\n4\n5\n7\n8\n10\n");
}

TEST(build_mgr, float_basics) {
	cleanTestEnv();
	// flo64/flo32 var-decl/init (float and int literals), float-to-int cast for output
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/018_float_basics.pa");
	ASSERT_EQ(output, "3\n2\n5\n3\n");
}

TEST(build_mgr, float_mixed_args) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/020_float_mixed_args.pa");
	// Case 1: interleaved int/float args (all registers)
	// Case 2: int overflow to stack, float in xmm
	// Case 3: float overflow to stack (9 floats)
	ASSERT_EQ(output,
		"10 3.500000 20\n"
		"1 2 3 4 5 6 7 0.500000\n"
		"1.000000 2.000000 3.000000 4.000000 5.000000 6.000000 7.000000 8.000000 9.000000\n");
}

TEST(build_mgr, int_to_float_implicit) {
	cleanTestEnv();
	// int32/int64 variables assigned to flo64 without explicit cast
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/022_int_to_float_implicit.pa");
	ASSERT_EQ(output, "7.000000\n-100.000000\n");
}

TEST(build_mgr, int_convert_extra) {
	cleanTestEnv();
	// int8/16 widening and int32/16->int8 narrowing
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/023_int_convert_extra.pa");
	ASSERT_EQ(output, "100 100 300 -56 44\n");
}

TEST(build_mgr, float32_convert) {
	cleanTestEnv();
	// flo64<->flo32, flo32->int, int->flo32, int8/16->flo32/64
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/024_float32_convert.pa");
	ASSERT_EQ(output, "3 3 3\n10.000000 5.000000 12.000000\n5.000000\n42.000000\n");
}

TEST(build_mgr, uint_convert) {
	cleanTestEnv();
	// uint widening/narrowing and uint->float implicit
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/025_uint_convert.pa");
	ASSERT_EQ(output, "200 200 200\n200\n200.000000 200.000000\n300.000000 70000.000000\n");
}

TEST(build_mgr, float_arith) {
	cleanTestEnv();
	// flo64 and flo32 arithmetic: +, -, *, /
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/026_float_arith.pa");
	ASSERT_EQ(output, "5.000000 1.000000 6.000000 1.500000\n5.000000 1.000000 6.000000 1.500000\n");
}

TEST(build_mgr, float_cmp) {
	cleanTestEnv();
	// flo64 comparison: <, >, ==
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/027_float_cmp.pa");
	ASSERT_EQ(output, "1\n0\n0\n");
}

// Float values in XMM registers: across calls, in loops, under register
// pressure, as params and multiple returns, and an address-taken local.
TEST(build_mgr, float_regs) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/382_float_regs.pa");
	ASSERT_EQ(output, "22.5\n38\n8.38411\n6\n7 12\n63\n3 0.75\n");
}

TEST(build_mgr, float_neg) {
	cleanTestEnv();
	// flo64 unary negation: literal neg and variable neg via ->
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/028_float_neg.pa");
	ASSERT_EQ(output, "-3.500000\n-2.000000\n");
}

TEST(build_mgr, float_newton) {
	cleanTestEnv();
	// Newton's method sqrt(2) using float arith, neg, if, while
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/029_float_newton.pa");
	ASSERT_EQ(output, "sqrt(2) = 1.414214\n");
}

TEST(build_mgr, float_int_mixed) {
	cleanTestEnv();
	// Covers both operand orders: usualArithConv's float tie-break is not
	// commutative in the code path taken (left vs right operand).
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/030_float_int_mixed.pa");
	ASSERT_EQ(output, "5.000000\n30.000000\n4.000000\n5.000000\n5.000000\n");
}

TEST(build_mgr, flo80) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/438_flo80.pa");
	ASSERT_EQ(output,
		"0.33333333333333333334 0.10000000000000000000 0.33333333333333333334 0.33333333333333331483\n"
		"0.50 -0.50 0.12\n"
		"1 1 0 0\n"
		"1.414214\n"
		"-3.0 250.0 -300.0 60000.0 -70000.0 4000000000.0 -5000000000.0 18446744073709551615.0 1.5 2.5\n"
		"-7 0 -7 0 -7 4294967295 -7 18446744073709551615 -7.75 -7.75\n"
		"2.00\n"
		"11.0 5 9.0\n"
		"16.875\n"
		"-4.50\n"
		"4.50\n"
		"1 2 3 4 5 6 1.00 8 0.50 10\n"
		"2.50 7 6.00\n"
		"5.00 5.00 8.00\n"
		"-4999999999.0\n"
		"-6.25 -15.50\n");
}

TEST(build_mgr, float32_cmp) {
	cleanTestEnv();
	// flo32 comparison: !=, ==, <, > (exercises ucomiss and setne)
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/031_float32_cmp.pa");
	ASSERT_EQ(output, "1\n0\n1\n0\n");
}

TEST(build_mgr, logical_ops) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/040_logical_ops.pa");
	ASSERT_EQ(output, "1\n0\n1\n1\n");
}

TEST(build_mgr, uint_literal) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/044_uint_literal.pa");
	ASSERT_EQ(output, "18446744073709551615\n");
}

TEST(build_mgr, type_alias) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/083_type_alias.pa");
	ASSERT_EQ(output, "5\n42\n");
}

TEST(build_mgr, toplevel_call_named_return_struct) {
	cleanTestEnv();
	// Regression: a top-level call with a struct-typed @!T named return crashed
	// palan-sa ("unknown prim type-name: Point") before signature struct-normalization.
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/129_toplevel_call_named_return_struct.pa");
	ASSERT_EQ(output, "20\n");
}

TEST(build_mgr, sign_cross_convert) {
	// Regression: emitConvert had no signed<->unsigned branches, so every case
	// below used to abort with rc=134. Covers the full cross-signedness matrix.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/141_sign_cross_convert.pa");
	ASSERT_EQ(output,
		"7 7 7 7\n"
		"255 255 255 65535 65535 4294967295\n"
		"65535 4294967295 18446744073709551615 4294967295 18446744073709551615 18446744073709551615\n"
		"-1 -1 -1 -1\n"
		"255 65535 4294967295 18446744073709551615\n"
		"-1 -1 -1 -1 -1 -1\n"
		"255 255 255 65535 65535 4294967295\n");
}

TEST(build_mgr, uint_narrow_arith) {
	// Regression: arithmetic mnemonic tables fell through to the 64-bit default
	// for Uint8/16/32 while sizedRegName already sized them narrower -- e.g.
	// `uint32 a + uint32 b` emitted `movl` into a 32-bit reg then `addq`, which
	// the assembler rejects.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/144_uint_narrow_arith.pa");
	ASSERT_EQ(output, "4 240 0\n4 65520 65476 0\n4 4294967280 4294967236 0\n");
}

TEST(build_mgr, uint_lit_narrow) {
	// Regression: a `u`-suffixed literal (lit-uint) deserialized with no type
	// field, so codegen always emitted a 64-bit MovImm regardless of the
	// declared width, and lowerVarDeclStmt never routed it through InitVar --
	// reassignment produced mismatched widths. Uint64 and unsuffixed literals
	// (lit-int, SA-retyped) never exposed this.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/145_uint_lit_narrow.pa");
	ASSERT_EQ(output, "44\n50\n4464\n12345\n14745824\n100\n");
}

TEST(build_mgr, bitwise_ops) {
	// `&` `|` `^` `~` were entirely unimplemented -- `&` parsed
	// but returned "not-impl" in SA, `|`/`^` weren't even lexed, `~` didn't exist.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/146_bitwise_ops.pa");
	ASSERT_EQ(output, "8 14 6 -13\n1\n61440 61503 63\n");
}

TEST(build_mgr, call_arg_in_func_body) {
	// Complements param_loop_call_arg's loop-region case with the straight-line
	// case: a genuine 2-cycle swap, and a 3-arg call whose bystander resolves
	// before the 2-cycle, exercising emitSafeRegMoves' cycle-break path when
	// the cycle isn't at index 0.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/154_call_arg_in_func_body.pa");
	ASSERT_EQ(output, "direct=7\nviacopy=7\ntwo=7 8\ng=22 11\ng4=1 3 2\n");
}

TEST(build_mgr, neg_lit_narrow_init) {
	// A negated literal now adopts the initializer's expected type instead of
	// always widening to int64/flo64 first and tripping narrowing diagnostics.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/155_neg_lit_narrow_init.pa");
	ASSERT_EQ(output, "-1 -1.500000 -200\n");
}

TEST(build_mgr, usual_arith_conv) {
	// Regression: a mixed signed/unsigned pair silently fell through
	// typeCompat's ExplicitCast with no convert node, in a binary operator
	// (m & big) and a call argument (uint32 -> int64 param).
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/158_usual_arith_conv.pa");
	ASSERT_EQ(output, "255\n4294967295\n");
}

TEST(build_mgr, bool_type)
{
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/214_bool.pa");
	ASSERT_EQ(output, "1 0 1 0\n0 1\n2 1 -1 -2\n1\n0 1\n3 1\n");
}

TEST(build_mgr, int_literal_range)
{
	// A uint64 literal above INT64_MAX used to crash codegen's stoll.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/194_int_literal_range.pa");
	ASSERT_EQ(output, "18446744073709551600 -128 127\n");
}

TEST(build_mgr, hex_literal)
{
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/469_hex_literal.pa");
	ASSERT_EQ(output, "-1 -1 4294967295 4294967295 -1 18446744073709551615 -128\n"
		"-2147483648 2147483647 -128 -2 -3\neq\neq\neq\n-16777216 -1\n"
		"-16777216 4278190335 16 255 -1\n-16776962 -16776961\neq\n");
}

TEST(build_mgr, int64_imm_range)
{
	// mov to memory only encodes a sign-extended imm32, so wider values
	// failed to assemble.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/195_int64_imm_range.pa");
	ASSERT_EQ(output, "3000000000 -9223372036854775807 9223372036854775808\n-3000000000\n");
}

TEST(build_mgr, unsigned_cmp)
{
	// Unsigned comparisons used signed setCC, so a value with its top bit set
	// compared as negative.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/196_unsigned_cmp.pa");
	ASSERT_EQ(output, "001101\n001101\n001101\n001101\n110001\nif ok\n6\n");
}

TEST(build_mgr, stack_arg_narrow_int)
{
	// Stack-passed arguments narrower than 64 bits were stored with movq,
	// which fails to assemble for a sized register source.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/197_stack_arg_narrow_int.pa");
	ASSERT_EQ(output, "1 2 3 4 5 -4 4000000001\n"
	                  "1 2 3 4 5 -299 -69999 -5\n"
	                  "1 2 3 4 5 -300 -70000 4000000000\n"
	                  "-699990393\n-700000493\n");
}

TEST(build_mgr, mul_8bit)
{
	// 8-bit multiply was emitted as imulq on byte registers, which fails to assemble.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/198_mul_8bit.pa");
	ASSERT_EQ(output, "-15 44 -128\n144 255\n44 144\n");
}

TEST(build_mgr, divmod_width_sign)
{
	// Div/Mod always used movq+cqto+idivq: narrower operands failed to assemble
	// and unsigned operands were divided as signed.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/199_divmod_width_sign.pa");
	ASSERT_EQ(output, "-3 -1 -128 0\n-4285 -5\n-666666666 -2\n-1285714285714285714 -2\n"
	                  "35 5 9285 5\n571428571 3\n1844674407370955160 0\n-128 500000000\n");
}

TEST(build_mgr, divmod_param_rdx)
{
	// The 3rd integer param arrives in %rdx, which every Div/Mod overwrites.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/492_divmod_param_rdx.pa");
	ASSERT_EQ(output, "103 101 97 99 97\n103 101 103 101\n40 309\n");
}

TEST(build_mgr, pln_float_call)
{
	// Palan calls passed every arg in intArgs[j] and returned in %rax regardless
	// of type, so float params/returns failed to assemble.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/200_pln_float_call.pa");
	ASSERT_EQ(output, "2.000000\n4.500000 2.500000\n21.750000\n"
	                  "9.000000 10.000000 600 700 800\n3655.000000\n"
	                  "x=1.250000\n2.500000\n3 1.500000 2 1.000000\n0.500000\n");
}

TEST(build_mgr, multiret_recv_swap)
{
	// Results were copied to their dsts in reverse order, clobbering a return
	// register still holding a later-copied result when dsts sit in arg registers.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/202_multiret_recv_swap.pa");
	ASSERT_EQ(output, "2 1\n3 1 2\n20 2.500000 10\n");
}

TEST(build_mgr, int_lit_float_ctx) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/203_int_lit_float_ctx.pa");
	ASSERT_EQ(output, "2.0 2.5 3.0\n3.0 2.0\n7.0\n");
}

TEST(build_mgr, mixed_type_var_decl) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/206_mixed_type_var_decl.pa");
	ASSERT_EQ(output, "7 5000000000\n3\n1 4\n5 6\n");
}

TEST(build_mgr, uint64_float_convert) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/209_uint64_float_convert.pa");
	ASSERT_EQ(output,
		"0 9007199254740992 9223372036854775808 18446744073709551616 9223372036854777856\n"
		"0 9007199254740992 9223372036854775808 18446744073709551616\n"
		"18446744073709551616 9223372036854775808 9223372036854775808.0\n"
		"18000000000000000000 12345 9223372036854775808\n"
		"18446744073709549568\n");
}

TEST(build_mgr, char_literal) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/217_char_literal.pa");
	ASSERT_EQ(output, "quit 113\n98 10 92\n");
}

TEST(build_mgr, const_typed_context) {
	// A const is typed by its reference context, like the literal it names.
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/220_const_typed_context.pa");
	ASSERT_EQ(output, "x 22 40 23 20.0 10.0\n");
}

TEST(build_mgr, named_ret_init) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/240_named_ret_init.pa");
	ASSERT_EQ(output, "5 21 7 3.0\n3 4\n");
}

TEST(build_mgr, tapple_assign) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/241_tapple_assign.pa");
	ASSERT_EQ(output, "4 2\n2 1\n2 2\n");
}

TEST(build_mgr, tapple_decl_convert) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/244_tapple_decl_convert.pa");
	ASSERT_EQ(output, "4 2.0\n");
}

// The arguments choose among functions returning different types, which also lets
// `next` be called without `for` when another type has one.
TEST(build_mgr, tapple_overload_by_args_mtrace) {
	expectMtraceRun("480_tapple_overload_by_args_mtrace",
		"4 2 5 5 1\n4 2.0\n2 2 7 7\n1 10\n3 4 w0 w1 \n", 23);
}

TEST(build_mgr, bool_cmp_result) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/242_bool_cmp_result.pa");
	ASSERT_EQ(output, "1 1 0\n0\n6\n1 2 0\n1 0 1\n");
}

TEST(build_mgr, bool_literal) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/243_bool_literal.pa");
	ASSERT_EQ(output, "1 0 0 1\n1\n1 2 1 -1\n1 1\n");
}

TEST(build_mgr, enum_type) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/258_enum.pa");
	ASSERT_EQ(output, "0 6 6 1\n-3 5000000000 5 11\n6 -3 3\n6 5 5\n");
}

TEST(build_mgr, sizeof) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/261_sizeof.pa");
	ASSERT_EQ(output, "56 32 16\n");
}

TEST(build_mgr, alias_cast) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/267_alias_cast.pa");
	ASSERT_EQ(output, "44 2 1\n");
}

TEST(build_mgr, float_exponent_no_point) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/271_float_exponent_no_point.pa");
	ASSERT_EQ(output, "10000000000.0 0.001 200000.0 600.0\n");
}

TEST(build_mgr, as_cast) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/288_as_cast.pa");
	ASSERT_EQ(output, "2 1\nok\n7 1\n9\n40 0\n");
}

TEST(build_mgr, const_expr) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/291_const_expr.pa");
	ASSERT_EQ(output, "28 5 4.5\n");
}

TEST(build_mgr, shift) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/293_shift.pa");
	ASSERT_EQ(output, "2147483644 144 2 2\n15 40\n2147483644 144 2 2 5 3\n-1 -3 -56 -56\n3 5 116\n-64 0 -2305843009213693952\n");
}

// The count is taken modulo the width; debug and release agree.
TEST(build_mgr, rotate) {
	cleanTestEnv();
	const string expected = "34567812 78123456\n34567812 78123456 34567812\n12345678 12345678\n3 c0 3\n18 180\n"
		"9223372036854775807 8000000000000000\n80000000 23456781 45678123\nc0000000 c0000000\n1 -16384\n80000001 40\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/528_rotate.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/rotate_bin ../test/testdata/build-mgr/528_rotate.pa"), "");
	ASSERT_EQ(execTestCommand("out/rotate_bin"), expected);
}

TEST(build_mgr, const_div) {
	cleanTestEnv();
	const string expected = "0 0 0 0\n0 0 0 0\n-2147483647 0 2147483647 0\n2635249153387078802 1 18446744073709551615\n-42 -2 1\n7 0 9 0\n1.25 3\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/529_const_div.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/const_div_bin ../test/testdata/build-mgr/529_const_div.pa"), "");
	ASSERT_EQ(execTestCommand("out/const_div_bin"), expected);
}

// Debug and release, which also moves the part of an index a loop does not change out of it.
TEST(build_mgr, index_arith) {
	cleanTestEnv();
	const string expected = "8372 50 1\n5 10 0\n30 9090\n15\n57\n339\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/530_index_arith.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/index_arith_bin ../test/testdata/build-mgr/530_index_arith.pa"), "");
	ASSERT_EQ(execTestCommand("out/index_arith_bin"), expected);
}

TEST(build_mgr, frame_elems) {
	cleanTestEnv();
	const string expected = "5584 739\n109 193\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/540_frame_elems.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/frame_elems_bin ../test/testdata/build-mgr/540_frame_elems.pa"), "");
	ASSERT_EQ(execTestCommand("out/frame_elems_bin"), expected);
}

TEST(build_mgr, loop_reload) {
	cleanTestEnv();
	const string expected = "45 136 3809 3904 6 223.5 15\n4648\n45 -6624\n0 5 9 7.2 12\n45\n8874909\n572 8\n17616 8\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/541_loop_reload.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/loop_reload_bin ../test/testdata/build-mgr/541_loop_reload.pa"), "");
	ASSERT_EQ(execTestCommand("out/loop_reload_bin"), expected);
}

TEST(build_mgr, unread_init) {
	cleanTestEnv();
	const string expected = "1 7.50 7.50 -2.00\n44017 20\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/542_unread_init.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/unread_init_bin ../test/testdata/build-mgr/542_unread_init.pa"), "");
	ASSERT_EQ(execTestCommand("out/unread_init_bin"), expected);
}

TEST(build_mgr, instr_select) {
	cleanTestEnv();
	const string expected = "1 0 1 0\n-1 0 1 22\n42 41 -12 3826002220\n70 7 2\n16 14 -24 4 14 10 3\n6 10 254\n1 3 5 7\n108\n49155 3.5 8\nup 4000000000 9 7\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/531_instr_select.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/instr_select_bin ../test/testdata/build-mgr/531_instr_select.pa"), "");
	ASSERT_EQ(execTestCommand("out/instr_select_bin"), expected);
}

TEST(build_mgr, select_move) {
	cleanTestEnv();
	const string expected = "1 2 1\n200 7\n0 1\n7 100\n250 9\n37670 37 5 10\n8 3 7 0\n15 0 2.25 0.50\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/511_select_move.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/select_move_bin ../test/testdata/build-mgr/511_select_move.pa"), "");
	ASSERT_EQ(execTestCommand("out/select_move_bin"), expected);
}

// Release also moves what a loop does not change out of it.
TEST(build_mgr, common_exprs) {
	cleanTestEnv();
	string expected = "56 54 24\n0 0 9\n33\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/512_common_exprs.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/512_common_exprs ../test/testdata/build-mgr/512_common_exprs.pa"), "");
	ASSERT_EQ(execTestCommand("out/512_common_exprs"), expected);
}

// Release expands the calls in the loop, and their counts become immediates.
TEST(build_mgr, fold_constants) {
	cleanTestEnv();
	string expected = "1748409635 44 12240\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/513_fold_constants.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/513_fold_constants ../test/testdata/build-mgr/513_fold_constants.pa"), "");
	ASSERT_EQ(execTestCommand("out/513_fold_constants"), expected);
}

// Release returns from a base case before building the frame.
TEST(build_mgr, quick_exit) {
	cleanTestEnv();
	string expected = "6765 46 110\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/514_quick_exit.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/514_quick_exit ../test/testdata/build-mgr/514_quick_exit.pa"), "");
	ASSERT_EQ(execTestCommand("out/514_quick_exit"), expected);
}

// Where the release transforms must leave the code as it is: a division a loop
// that runs no times must not do first, among others.
TEST(build_mgr, transform_guards) {
	cleanTestEnv();
	string expected = "5 55 7 6 1 10\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/525_transform_guards.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/525_transform_guards ../test/testdata/build-mgr/525_transform_guards.pa"), "");
	ASSERT_EQ(execTestCommand("out/525_transform_guards"), expected);
}

TEST(build_mgr, float_neg_on_stack) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/390_float_neg_on_stack.pa"),
		"1\n2\n3\n4\n5\n6\n-2.500000\n");
}

TEST(build_mgr, int_results_on_stack) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/494_int_results_on_stack.pa"),
		"1\n2\n63 -3 -4 2\n30\n");
}

TEST(build_mgr, float_compare_on_stack) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/495_float_compare_on_stack.pa"),
		"a\nlt\n");
}

// Any number of arguments, string literals for borrowed arrays, through a
// function pointer and after `->`; a function taking no variadic argument is
// chosen when the other one does not fit.
TEST(build_mgr, variadic) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/406_variadic.pa");
	ASSERT_EQ(output, "n=3 11\nn=0 10\n0:a 1:bc 2:def \n\nn=2 102\nn=1 15\n1 2\n");
}

TEST(build_mgr, type_inference_mtrace) {
	expectMtraceRun("496_type_inference_mtrace", "10 1.5 hello 7\n5 6 5 7 6\n3 10.0 3 2\n1 9\n3 5 1 10 5\n6 10\n", 16);
}

// '(..)' after an element or a call's result calls the function pointer it gives.
TEST(build_mgr, call_through_term) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/498_call_through_term.pa");
	ASSERT_EQ(output, "4 6 4 6 4\n4 4 7\nhi 5\n");
}

// A value chained to a call through a function pointer is evaluated before the pointer.
TEST(build_mgr, chain_func_ptr) {
	cleanTestEnv();
	string output = execTestCommand("bin/palan ../test/testdata/build-mgr/499_chain_func_ptr.pa");
	ASSERT_EQ(output, "6 4 7 4 6 4 7\n20 1\n2 2\n10\n");
}

// A chain evaluated first, received by a tapple declaration or assignment.
TEST(build_mgr, chain_tapple_mtrace) {
	expectMtraceRun("497_chain_tapple_mtrace", "1 3\n5 3\n9 4\n1 2\n5 3\n", 3);
}

// A loop's tail copied into the branch that jumped to it gives what the loop did.
TEST(build_mgr, loop_tail) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/535_loop_tail.pa"), "441\n");
	ASSERT_EQ(execTestCommand("bin/palan --release -o out/535_loop_tail ../test/testdata/build-mgr/535_loop_tail.pa"), "");
	ASSERT_EQ(execTestCommand("out/535_loop_tail"), "441\n");
}

// An element carried from the iteration that stored it gives what memory did.
TEST(build_mgr, carry_store) {
	cleanTestEnv();
	string expected = "39 4109 4 46\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/536_carry_store.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan --release -o out/536_carry_store ../test/testdata/build-mgr/536_carry_store.pa"), "");
	ASSERT_EQ(execTestCommand("out/536_carry_store"), expected);
}

TEST(build_mgr, carry_break) {
	cleanTestEnv();
	string expected = "7 0\n7 -1\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/537_carry_break.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan --release -o out/537_carry_break ../test/testdata/build-mgr/537_carry_break.pa"), "");
	ASSERT_EQ(execTestCommand("out/537_carry_break"), expected);
}

TEST(build_mgr, loop_tail_kinds) {
	cleanTestEnv();
	string expected = "1254 32 117 816\n7.454 1661 263 173\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/539_loop_tail_kinds.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan --release -o out/539_loop_tail_kinds ../test/testdata/build-mgr/539_loop_tail_kinds.pa"), "");
	ASSERT_EQ(execTestCommand("out/539_loop_tail_kinds"), expected);
}

// A loop whose load may read another element than the one stored gives what memory did.
TEST(build_mgr, carry_not) {
	cleanTestEnv();
	string expected = "410000\n816988\n727714\n20\n359204\n410000\n727714\n621068\n"
		"802534\n555409\n309080\n20789\n359204\n359204\n359204\n727714\n"
		"865472\n723029\n555409\n359204\n359204\n19627\n472064\n402334\n"
		"727714\n89374\n745765\n62.072\n55.665\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/538_carry_not.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan --release -o out/538_carry_not ../test/testdata/build-mgr/538_carry_not.pa"), "");
	ASSERT_EQ(execTestCommand("out/538_carry_not"), expected);
}

// A release build expands calls; the program prints what a debug build does.
TEST(build_mgr, inline_release) {
	cleanTestEnv();
	string expected = "7.5 22.5 573 120\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/509_inline.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/509_inline ../test/testdata/build-mgr/509_inline.pa"), "");
	ASSERT_EQ(execTestCommand("out/509_inline"), expected);
}

// A release build pushes the saved registers where the frame holds nothing else.
TEST(build_mgr, pushed_frame) {
	cleanTestEnv();
	string expected = "801 6765 1830\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/543_pushed_frame.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/543_pushed_frame ../test/testdata/build-mgr/543_pushed_frame.pa"), "");
	ASSERT_EQ(execTestCommand("out/543_pushed_frame"), expected);
}

// An int32 counter from 0 is an index without widening, in a register or on the stack.
TEST(build_mgr, nonneg_index) {
	cleanTestEnv();
	string expected = "136 3 8 22383716\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/544_nonneg_index.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/544_nonneg_index ../test/testdata/build-mgr/544_nonneg_index.pa"), "");
	ASSERT_EQ(execTestCommand("out/544_nonneg_index"), expected);
}

// Joined strings are one literal in a const, an argument, its default and an array's bytes.
TEST(build_mgr, str_join) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/547_str_join.pa"),
		"37 10\nabcd\nxyz\npq<>|r[]|uv\n");
}

TEST(build_mgr, slice) {
	cleanTestEnv();
	string expected = "at 294 700 532 209\nazzdefg z 6 7 244\nat 5 e o\n70 60\n5 2 2\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/548_slice.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/548_slice ../test/testdata/build-mgr/548_slice.pa"), "");
	ASSERT_EQ(execTestCommand("out/548_slice"), expected);
}

// The array a part is of is reached once, a part comes with variadic
// arguments, and int8 and uint8 parts are given as each other.
TEST(build_mgr, slice_args) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/552_slice_args.pa"),
		"pick pick 4 b 4\n300 303 411\n3 y\n4 7\n");
}

// A borrow in a struct laid out in an array is given by name, as any other is.
TEST(build_mgr, len_field_of_elem) {
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/560_len_field_of_elem.pa"),
		"2 2 2\n2 2 3\n2 2 2\n");
}

// The first byte in a set of ranges, for the parts of an HTTP head: every byte
// value, and every place in parts of 0 to 33 bytes.
TEST(build_mgr, find_in_ranges) {
	cleanTestEnv();
	string expected = "path: 34 stops, 595 places, 0 wrong\nname: 181 stops, 595 places, 0 wrong\n"
		"value: 32 stops, 595 places, 0 wrong\nline: 2 stops, 595 places, 0 wrong\n"
		"[/index.html?q=1] [Host] [example.com]\n";
	ASSERT_EQ(execTestCommand("bin/palan --debug ../test/testdata/build-mgr/553_find_in_ranges.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan --release ../test/testdata/build-mgr/553_find_in_ranges.pa"), expected);
}

// 'pack for' finds what a loop over the elements does, reads nothing past the
// array, and keeps the pack over calls.
TEST(build_mgr, pack_for) {
	cleanTestEnv();
	string expected = "0\npath: 595 places, 0 wrong\nname: 595 places, 0 wrong\n"
		"value: 595 places, 0 wrong\nline: 595 places, 0 wrong\n"
		"[0: 16 3] 8 0\n[16: 16 3] 1 0\n[32: 16 2] 2 0\n[48: 4 4] 2 0\n12.0 42\n0 0\n32 0\n124\n1922\n6\n619\n";
	// The level this machine has may be the older one too.
	for (string cpu : {"x86-64", "native"})
		for (string mode : {"--debug", "--release"})
			ASSERT_EQ(execTestCommand("bin/palan --cpu=" + cpu + " " + mode + " ../test/testdata/build-mgr/554_pack_for.pa"), expected)
				<< cpu << mode;
}

// Comparisons of a pack are those of its elements, for every byte value and in either order.
TEST(build_mgr, pack_mask) {
	cleanTestEnv();
	string expected = "0 0\n[0: 16 0 3 3 16 0]\n0 0\n[16: 3 5 0 3 16 0]\n5 0\n[32: 2 0 6 2 7 0]\n7 2\n42\n707\n";
	ASSERT_EQ(execTestCommand("bin/palan --debug ../test/testdata/build-mgr/555_pack_mask.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan --release ../test/testdata/build-mgr/555_pack_mask.pa"), expected);
}

TEST(build_mgr, pack_for_flow) {
	cleanTestEnv();
	for (string mode : {"--debug", "--release", "--cpu=x86-64 --release"})
		ASSERT_EQ(execTestCommand("bin/palan " + mode + " ../test/testdata/build-mgr/562_pack_for_flow.pa"), "0\n") << mode;
}

TEST(build_mgr, inline_end) {
	cleanTestEnv();
	for (string mode : {"--debug", "--release"})
		ASSERT_EQ(execTestCommand("bin/palan " + mode + " ../test/testdata/build-mgr/563_inline_end.pa"), "4507700 22.5\n") << mode;
}

// A part a function returns or a field holds keeps its count, also through a module's interface.
TEST(build_mgr, slice_ret_field) {
	cleanTestEnv();
	string expected = "4 c 4 229\nst: example\n4 8 e 1 40\n3 8\npick 2 b\npick 0 4\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/549_slice_ret_field.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/549_slice_ret_field ../test/testdata/build-mgr/549_slice_ret_field.pa"), "");
	ASSERT_EQ(execTestCommand("out/549_slice_ret_field"), expected);
}

TEST(build_mgr, unsigned_div) {
	cleanTestEnv();
	string expected = "87 2927 -140 171\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/546_unsigned_div.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/546_unsigned_div ../test/testdata/build-mgr/546_unsigned_div.pa"), "");
	ASSERT_EQ(execTestCommand("out/546_unsigned_div"), expected);
}

// g, crossing the call, takes a register a loop's values may evict it from,
// after the value moved into it took the same one.
TEST(build_mgr, float_partner_evicted) {
	cleanTestEnv();
	string expected = "0.500000\n2228.202721\n";
	ASSERT_EQ(execTestCommand("bin/palan ../test/testdata/build-mgr/545_float_partner_evicted.pa"), expected);
	ASSERT_EQ(execTestCommand("bin/palan -o out/545_float_partner_evicted ../test/testdata/build-mgr/545_float_partner_evicted.pa"), "");
	ASSERT_EQ(execTestCommand("out/545_float_partner_evicted"), expected);
}
