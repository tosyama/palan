/// semantic analyzer error case tests: structs and pointers
///
/// @file errorStructTests.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <gtest/gtest.h>
#include "../test-base/testBase.h"
#include "saTestUtil.h"

using namespace std;

TEST(sa_error, unknown_struct)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_060_unknown_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("unknown type"), string::npos);
}

TEST(sa_error, unknown_field)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_061_unknown_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("has no field"), string::npos);
}

TEST(sa_error, non_prim_struct_field)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_062_non_prim_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":1:1: error: unsupported struct field type"), string::npos);
}

TEST(sa_error, recursive_struct)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_069_recursive_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":1:1: error: struct 'A' recursively contains itself"), string::npos);
}

TEST(sa_error, field_assign_undef_var)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_063_field_assign_undef_var.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("Undefined variable"), string::npos);
}

TEST(sa_error, field_assign_non_struct)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_064_field_assign_non_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, field_assign_unknown_field)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_065_field_assign_unknown_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("has no field"), string::npos);
}

TEST(sa_error, field_assign_void_value)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_066_field_assign_void_value.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("Void function call cannot be used as a value"), string::npos);
}

TEST(sa_error, field_access_undef_var)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_067_field_access_undef_var.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("Undefined variable"), string::npos);
}

TEST(sa_error, field_access_non_struct)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_068_field_access_non_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, inline_as_value)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_070_inline_as_value.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":5:1: error: cannot convert 'Point' to 'int64'."), string::npos);
}

TEST(sa_error, field_on_prim)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_071_field_on_prim.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, write_readonly_ptr)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_072_write_readonly_ptr.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through"), string::npos);
}

TEST(sa_error, struct_field_unknown_type)
{
	// type Foo { BadType x; } — prim field with unknown type name
	// Covers: buildStructDef E_UnknownType for prim field (sz < 0 branch)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_073_struct_field_unknown_type.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":1:1: error: unknown type"), string::npos);
}

TEST(sa_error, embed_unknown_struct)
{
	// type Foo { $Unknown a; } — embed field with undefined struct name
	// Covers: buildStructDef E_UnknownType for embed field
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_074_embed_unknown_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":1:1: error: unknown type"), string::npos);
}

TEST(sa_error, field_access_on_arr_index_non_struct)
{
	// [4]int64 arr; printf("%ld\n", arr[0].x); — arr[i] is not a struct pointer
	// Covers: resolveObjectChain arr-index base case, non-struct value-type branch (E_FieldAccessOnNonStruct)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_078_field_access_on_arr_index_non_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, field_assign_on_arr_index_non_struct)
{
	// [4]int64 arr; 10 -> arr[0].x; — arr[i] is not a struct pointer
	// Covers: resolveObjectChain(forWrite=true) arr-index base case, non-struct value-type branch (E_FieldAccessOnNonStruct)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_079_field_assign_on_arr_index_non_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, field_access_on_not_impl_base)
{
	// An unsupported expression reached as the base of a field-access chain.
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_116_field_access_on_not_impl_base.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("this expression is not supported in this version."), string::npos);
}

TEST(sa_error, field_access_on_prim_arr_field_elem)
{
	// type Buf { [4]$int64 data; }; printf("%ld\n", buf.data[0].sub);
	// -- data[0] is a primitive embed-arr leaf, not a struct pointer
	// Covers: sa_expr_arr_index's primitive leaf branch feeding
	// into resolveObjectChain's arr-index base case, non-struct value-type branch
	// (E_FieldAccessOnNonStruct), exercised via an embedded struct field array
	// rather than a plain variable array (already covered by
	// field_access_on_arr_index_non_struct).
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_084_field_access_on_prim_arr_field_elem.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, field_assign_on_prim_arr_field_elem)
{
	// type Buf { [4]$int64 data; }; 10 -> buf.data[0].sub;
	// -- same as field_access_on_prim_arr_field_elem but through the write side
	// Covers: resolveObjectChain(forWrite=true) arr-index base case, non-struct
	// value-type branch (E_FieldAccessOnNonStruct), via embedded struct field array.
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_085_field_assign_on_prim_arr_field_elem.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, struct_arr_ptr_field_unknown_prim_type)
{
	// type T { [4]NoSuchType field; }; -- [n]T owned pointer array, prim leaf unknown
	// Covers: buildStructDef "arr" branch, non-embedded owned array field,
	// E_UnknownType
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_086_arr_ptr_field_unknown_prim_type.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":1:1: error: unknown type"), string::npos);
}

TEST(sa_error, struct_embed_arr_field_unknown_prim_type)
{
	// type T { [4]$NoSuchType field; }; -- [n]$T embed-arr, prim leaf unknown
	// Covers: buildStructDef "arr" branch, embed-arr prim-leaf case,
	// E_UnknownType
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_087_embed_arr_field_unknown_prim_type.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find(":1:1: error: unknown type"), string::npos);
}

TEST(sa_error, addr_of_on_param)
{
	// `@n;` where n is a function parameter, not a local variable
	// Covers: sa_expression addr-of E_AddrOfNotLocalVar branch
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_091_addr_of_on_param.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("address-of requires a local variable"), string::npos);
}

TEST(sa_error, addr_of_struct_ptr_var)
{
	// `@v;` where v is a `@!Point` local -- a struct pointer is passed by name,
	// and '@' on it would build a `struct T **`.
	// Covers: sa_expr_addr_of E_AddrOfBorrowed branch
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_092_addr_of_struct_ptr_var.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("'v' is already a borrow"), string::npos);
}

TEST(sa_error, addr_of_undefined)
{
	// `@undefined_name;` -- reuses the existing E_UndefinedVariable diagnostic
	// Covers: sa_expression addr-of not-found branch
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_093_addr_of_undefined.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("Undefined variable"), string::npos);
}

TEST(sa_error, addr_of_field_write_through_readonly)
{
	// `@Point p = s; @!int64 q = @!p.x;` -- p is a read-only struct pointer
	// (@T); taking a mutable address through one of its fields must not
	// launder read-only into mutable.
	// Covers: sa_expr_addr_of field-access branch -> resolveObjectChain(forWrite=true)
	// "id" case -> E_WriteThroughReadOnlyPtr
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_105_addr_of_field_write_through_readonly.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer '@T'"), string::npos);
}

TEST(sa_error, addr_of_field_immutable_ptr_hop)
{
	// `@!int64 p = @!n.next.val;` where `next` is `@Node` (read-only raw-ptr
	// field) -- the intermediate hop, not just the final field, must be
	// write-permission checked.
	// Covers: resolveObjectChain(forWrite=true) field-hop branch -> E_WriteToImmutablePtrField
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_106_addr_of_field_immutable_ptr_hop.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer field '@T'"), string::npos);
}

TEST(sa_error, addr_of_ptr_field)
{
	// `@s.in;` where `in` is a `@Inner` pointer field -- it is passed by name,
	// like a pointer variable.
	// Covers: sa_expr_addr_of field-access branch -> raw-ptr leaf -> E_AddrOfNotPrimitive
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_107_addr_of_ptr_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot take the address of"), string::npos);
}

TEST(sa_error, addr_of_unknown_field)
{
	// `@s.z;` where Point has no field `z`.
	// Covers: sa_expr_addr_of field-access branch -> findFieldOrExit -> E_UnknownField
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_108_addr_of_unknown_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("has no field"), string::npos);
}

TEST(sa_error, addr_of_call_not_addressable)
{
	// `@f();` -- a call returning a non-struct, outside a call argument.
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_110_addr_of_call.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot take the address of this expression"), string::npos);
}

TEST(sa_error, addr_of_field_readonly_arr_elem)
{
	// `@!int64 p = @!rpts[0].x;` where `rpts` is `[4]@Point` (read-only
	// pointer-slot array) -- the arr-index hop itself is the read-only
	// element, not just a field along the way.
	// Covers: resolveObjectChain(forWrite=true) "arr-index" branch -> E_WriteToReadOnlyArrElem
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_111_addr_of_field_readonly_arr_elem.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer array element"), string::npos);
}

TEST(sa_error, write_through_readonly_ptr)
{
	// `@int64 p = @x; 99 -> p[0];` -- deref write through a read-only `@T`
	// Covers: sa_arr_assign_stmt isWritableThrough branch (E_WriteThroughReadOnlyPtr)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_094_write_through_readonly_ptr.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer"), string::npos);
}

TEST(sa_error, write_readonly_ptr_var_field)
{
	// `@Point view = original; 20 -> view.x;` -- field write through a
	// read-only `@T`-typed plain local variable (not a struct field)
	// Covers: resolveObjectChain(forWrite=true) "id" isWritableThrough branch
	// (E_WriteThroughReadOnlyPtr)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_095_write_readonly_ptr_var_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer"), string::npos);
}

TEST(sa_error, ptr_mutability_upgrade)
{
	// `@int64 p = @x; @!int64 q = p;` -- binding a read-only pointer to a
	// mutable-typed destination
	// Covers: sa_var_decl ptrPermissionOk branch (E_PtrMutabilityUpgrade)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_096_ptr_mutability_upgrade.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot bind a read-only pointer"), string::npos);
}

TEST(sa_error, ptr_mutability_upgrade_assign)
{
	// `p -> q;` where p is `@int64` and q is `@!int64` -- plain assign-stmt
	// upgrade
	// Covers: sa_assign_stmt ptrPermissionOk branch (E_PtrMutabilityUpgrade)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_097_ptr_mutability_upgrade_assign.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot bind a read-only pointer"), string::npos);
}

TEST(sa_error, ptr_mutability_upgrade_return)
{
	// `func f() -> IntPtr { ...; return p; }` where IntPtr is an alias for
	// `@!int64` and p is `@int64` -- return-stmt upgrade
	// Covers: sa_return_stmt ptrPermissionOk branch (E_PtrMutabilityUpgrade)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_098_ptr_mutability_upgrade_return.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot bind a read-only pointer"), string::npos);
}

TEST(sa_error, ptr_mutability_upgrade_arr_assign)
{
	// `view -> wpts[0];` where view is `@Point` and wpts is `[4]@!Point` --
	// storing a read-only pointer value into a mutable pointer-slot array
	// element
	// Covers: sa_arr_assign_stmt ptrPermissionOk branch (E_PtrMutabilityUpgrade)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_099_ptr_mutability_upgrade_arr_assign.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot bind a read-only pointer"), string::npos);
}

TEST(sa_error, ptr_mutability_upgrade_field_assign)
{
	// `ro -> n1.next;` where ro is `@Node` and `next` is a `@!Node` field --
	// storing a read-only pointer value into a mutable pointer field
	// Covers: sa_field_assign ptrPermissionOk branch (E_PtrMutabilityUpgrade)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_100_ptr_mutability_upgrade_field_assign.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot bind a read-only pointer"), string::npos);
}

TEST(sa_error, ptr_mutability_upgrade_call_arg)
{
	// `take(ro);` where `take` takes `@!int64` and ro is `@int64` -- passing
	// a read-only pointer where a Palan function expects a mutable one
	// Covers: sa_expr_call ptrPermissionOk branch (E_PtrMutabilityUpgrade)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_101_ptr_mutability_upgrade_call_arg.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot bind a read-only pointer"), string::npos);
}

TEST(sa_error, assign_whole_struct_elem)
{
	// `other ->> pt[0];` -- `pt[0]` is the struct's storage, not a pointer
	// slot, so it cannot take over another struct's ownership.
	// Covers: sa_arr_assign_stmt addr-only guard (E_AssignToWholeStructElem)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_102_assign_whole_struct_elem.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot assign to a struct element as a whole"), string::npos);
}

TEST(sa_error, write_readonly_struct_ptr_field)
{
	// `42 -> ro[0].x;` where ro is `@Point` -- writing a field through a
	// read-only struct pointer via `p[i].field` is rejected, same as for a
	// struct stored in a read-only borrowed array.
	// Covers: resolveObjectChain(forWrite=true) arr-index branch (E_WriteThroughReadOnlyPtr)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_103_write_readonly_struct_ptr_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer"), string::npos);
}

TEST(sa_error, deref_unknown_struct_ptr)
{
	// `func f(@!Foo p) { p[0].bar; }` where `Foo` is never declared. gen-ast has
	// no symbol table, so `Foo` parses as a prim base-type, not a struct one --
	// sa_expr_arr_index's generic (non-struct) branch must reject
	// this at the SA boundary instead of letting elemSizeBytes' -1
	// "unknown type" sentinel leak into elem-size and crash palan-codegen
	// downstream (layer violation).
	// A local `@!Foo p;` var decl is
	// now rejected at declaration time (sa_var_decl), so only a parameter's
	// pointee (unchecked at signature normalization) still reaches this guard.
	// Covers: sa_expr_arr_index generic branch, sz<0 guard (E_UnknownType)
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_104_deref_unknown_struct_ptr.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("unknown type"), string::npos);
}

TEST(sa_error, addr_of_ptr_elem_not_addressable)
{
	// `@!wpts[0]` where `wpts` is `[4]@!Point` (pointer-slot array) -- the
	// element itself is already a pointer, so taking its address would be
	// a double indirection; out of scope.
	// Covers: sa_expr_addr_of arr-index branch, elem value-type type-kind != "prim" -> E_AddrOfNotPrimitiveElem
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_118_addr_of_ptr_elem.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot take the address of this array element"), string::npos);
}

TEST(sa_error, addr_of_readonly_ptr_elem)
{
	// `@!p[1]` where `p` is `@int64` (read-only pointer) -- `@!arr[i]` is
	// "get write permission to arr[i]", so it must be rejected the same way
	// a plain deref-write through a read-only pointer is.
	// Covers: sa_expr_addr_of arr-index branch, isMutable && !isWritableThrough -> E_WriteThroughReadOnlyPtr
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_119_addr_of_readonly_ptr_elem.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot write through read-only pointer"), string::npos);
}

TEST(sa_error, ptr_decl_unknown_type)
{
	// `@!@!NoSuchStruct p;` (pntr-of-pntr, to exercise the walk-through loop
	// too) -- sa_var_decl used to have no "pntr" branch in its dispatch guard,
	// so the pointee name was never validated at declaration time; without an
	// initializer, this used to compile silently and leave `p` referencing a
	// nonexistent type.
	// Covers: sa_var_decl pntr branch (incl. pntr-of-pntr walk), unknown
	// pointee prim name -> E_UnknownType
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_120_ptr_decl_unknown_type.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("unknown type"), string::npos);
}

TEST(sa_error, call_arg_ptr_mismatch_native)
{
	// convertCallArg used to pass any non-Prim
	// (pointer/struct) argument through unchecked -- `@!int32` bound to a
	// `@!int64` parameter of a Palan function compiled with no diagnostic
	// and the wrong access width at runtime.
	// Covers: convertCallArg via sa_expr_call (Palan callee), E_IncompatibleTypes
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_153_call_arg_ptr_mismatch_native.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot convert '@!int32' to '@!int64'"), string::npos);
}

TEST(sa_error, convert_for_binding_ptr_mismatch)
{
	// Same Incompatible gap as call_arg_ptr_mismatch_native, but through
	// convertForBinding's binding-site path (var-decl initializer here;
	// shared by assignment/array-assign/return/field-assign too).
	// Covers: convertForBinding, E_IncompatibleTypes
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_156_convert_for_binding_ptr_mismatch.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot convert '@!int32' to '@!int64'"), string::npos);
}

TEST(sa_error, deref_void_pointer)
{
	// `p[0]` where p is @!void -- void has no size, so
	// this must give a dedicated diagnostic rather than the misleading
	// "unknown type 'void'." that the shared sz<0 guard in
	// sa_expr_arr_index would otherwise produce.
	// Covers: sa_expr_arr_index void-pointee guard, E_DerefVoidPointer
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_166_deref_void_pointer.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot index or dereference a void pointer"), string::npos);
}

TEST(sa_error, deref_void_pointer_write)
{
	// Same guard as deref_void_pointer, reached via sa_arr_assign_stmt's
	// write path (`v -> p[0]`) instead of a read.
	// Covers: sa_expr_arr_index void-pointee guard, E_DerefVoidPointer
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_167_deref_void_pointer_write.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("cannot index or dereference a void pointer"), string::npos);
}

TEST(sa_error, field_access_through_prim_ptr_field)
{
	// Prerequisite fix: `s.p.q` where `p` is a
	// raw-ptr field with a primitive pointee (`@!int64 p;`) has nothing to
	// chain into -- resolveObjectChain must reject it as a non-struct hop,
	// not build a bogus pntr(struct("int64")) and fail later with an
	// unrelated "unknown type 'int64'." from requireCompleteStruct.
	// Covers: resolveObjectChain raw-ptr elemKind=="prim" guard,
	// E_FieldAccessOnNonStruct
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_168_field_access_through_prim_ptr_field.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa, "");
	ASSERT_NE(sa.find("field access on non-struct variable"), string::npos);
}

TEST(sa_error, struct_borrow)
{
	const pair<string, string> cases[] = {
		{"error_248_struct_borrow_no_addr_of.pa", ":4:1: error: a struct given to a '@T'/'@!T' pointer must be written as"},
		{"error_249_struct_borrow_c_no_addr_of.pa", ":4:1: error: a struct given to a '@T'/'@!T' pointer must be written as"},
		{"error_250_struct_borrow_init_no_addr_of.pa", ":3:1: error: a struct given to a '@T'/'@!T' pointer must be written as"},
		{"error_251_struct_borrow_ro_to_mut.pa", ":4:1: error: cannot bind a read-only pointer"},
		{"error_252_struct_borrow_owned_field_ro.pa", ":3:27: error: cannot write through read-only pointer"},
		{"error_253_ro_ptr_embed_arr_field_write.pa", ":3:21: error: cannot write through read-only pointer '@T'"},
		{"error_254_ro_ptr_embed_arr_field_addr_mut.pa", ":3:30: error: cannot write through read-only pointer '@T'"},
		{"error_255_ro_ptr_owned_arr_field_write.pa", ":3:21: error: cannot write through read-only pointer '@T'"},
		{"error_256_ro_ptr_embed_struct_arr_field_write.pa", ":3:21: error: cannot write through read-only pointer '@T'"},
		{"error_257_ro_ptr_owned_struct_arr_field_write.pa", ":3:21: error: cannot write through read-only pointer '@T'"},
		{"error_258_ro_ptr_ptr_slot_arr_field_store.pa", ":3:29: error: cannot write through read-only pointer '@T'"},
		{"error_259_ro_ptr_raw_ptr_field_index_write.pa", ":3:21: error: cannot write through read-only pointer '@T'"},
		{"error_260_mut_ptr_ro_elem_arr_field_write.pa", ":3:22: error: cannot write through read-only pointer array element"},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, struct_arr_2d)
{
	const pair<string, string> cases[] = {
		{"error_291_embed_struct_arr_2d_borrow_write_ro.pa", ":3:7: error: cannot write through read-only pointer '@T'"},
		{"error_292_embed_struct_arr_2d_borrow_owned.pa", "array shape '[2][3]$Point' does not match the borrowed array type '@[2][3]Point'."},
		{"error_293_struct_arr_2d_borrow_embed.pa", "array shape '[2][3]Point' does not match the borrowed array type '@[2][3]$Point'."},
		{"error_294_embed_struct_arr_2d_borrow_size.pa", "array shape '[2][4]$Point' does not match the borrowed array type '@[2][3]$Point'."},
		{"error_295_embed_struct_arr_2d_owned_sub.pa", ":3:1: error: cannot embed 'Box' with '$': it owns storage of its own; use 'Box' without '$'."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, struct_arr_lit)
{
	const pair<string, string> cases[] = {
		{"error_263_struct_lit_count.pa", ":2:21: error: struct 'Point' has 2 fields but its literal has 1 values."},
		{"error_264_struct_lit_dup_field.pa", ":2:26: error: field 'x' is given more than once in a struct literal."},
		{"error_265_struct_lit_missing_field.pa", ":2:15: error: the literal of struct 'Point' is missing field 'y'."},
		{"error_266_struct_lit_unknown_field.pa", ":2:21: error: struct 'Point' has no field 'z'."},
		{"error_267_struct_lit_ptr_field.pa", ":2:15: error: cannot convert 'int64' to '@!int32'."},
		{"error_268_struct_lit_narrowing.pa", ":3:17: error: Implicit conversion from 'int64' to 'int32' is not allowed"},
		{"error_693_dict_lit_prim_var.pa", ":1:11: error: a '{name: value}' literal can only be used as a struct or dictionary value"},
		{"error_269_dict_lit_prim_elem.pa", ":1:15: error: a '{name: value}' literal can only be used as a struct or dictionary value: a variable's initializer, the source of '->', a returned value, an element of an array literal, or an argument."},
		{"error_270_dict_lit_context.pa", ":3:5: error: parameter 'p' of type 'int32' cannot take a '{name: value}' literal: only a struct or dictionary parameter can."},
		{"error_1155_struct_lit_string_key.pa", ":2:18: error: a value of struct 'Point' names its fields; a string key is for a dictionary."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, ptr_slot_arr)
{
	const pair<string, string> cases[] = {
		{"error_282_prim_ptr_slot_arr_write_ro.pa", ":4:1: error: cannot write through read-only pointer '@T'"},
		{"error_283_ptr_slot_arr_borrow_elem_upgrade.pa", "array shape '[2]@P' does not match the borrowed array type '@[2]@!P'."},
		{"error_284_ptr_slot_arr_borrow_narrow_mut_slots.pa", "array shape '[2]@!P' does not match the borrowed array type '@![2]@P'."},
		{"error_285_ptr_slot_arr_borrow_owned_arr.pa", "array shape '[2]P' does not match the borrowed array type '@![2]@!P'."},
		{"error_286_ptr_slot_arr_borrow_write_ro_slot.pa", ":3:2: error: cannot write through read-only pointer '@T'"},
		{"error_287_ptr_slot_arr_borrow_write_ro_elem.pa", ":3:7: error: cannot write through read-only pointer array element"},
		{"error_288_prim_ptr_slot_arr_borrow_as_prim.pa", "array shape '[2]@int32' does not match the borrowed array type '@[2]int32'."},
		{"error_290_arr_borrow_runtime_inner_size.pa", "array shape '[2][?]int32' does not match the borrowed array type '@[2][3]int32'."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, embed_owning_struct)
{
	// Owned array fields count as owning just like owned struct fields.
	const pair<string, string> cases[] = {
		{"error_326_embed_arr_owning_arr_field.pa", ":2:1: error: cannot embed 'W' with '$': it owns storage of its own"},
		{"error_327_embed_arr_2d_owning_arr_field.pa", ":2:1: error: cannot embed 'W' with '$': it owns storage of its own"},
		{"error_328_embed_arr_field_owning_arr_field.pa", ":2:1: error: cannot embed 'W' with '$': it owns storage of its own"},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, field_init)
{
	const pair<string, string> cases[] = {
		{"error_947_field_init_not_const.pa", ":2:27: error: the initializer of field 'x' must be a compile-time constant."},
		{"error_948_field_init_ptr_not_null.pa", ":2:17: error: the initializer of pointer field 'p' must be null."},
		// Constants fold, but a comparison is not one.
		{"error_949_field_init_compare.pa", ":1:19: error: the initializer of field 'b' must be a compile-time constant."},
		{"error_950_field_arr_init_not_lit.pa", ":1:23: error: Implicit conversion from 'flo64' to 'int32' is not allowed"},
		{"error_1142_field_init_nested_not_const.pa", ":2:21: error: the initializer of field 'a' must be a compile-time constant."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, struct_field_size)
{
	const pair<string, string> cases[] = {
		{"error_431_struct_field_var_size.pa", ":4:2: error: struct field array size must be a compile-time constant integer; 'n' is not a const."},
		{"error_567_struct_field_var_size_top.pa", ":2:1: error: struct field array size must be a compile-time constant integer; 'n' is not a const."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, struct_ptr_elem_copy)
{
	const pair<string, string> cases[] = {
		{"error_440_copy_to_readonly_ptr_elem.pa", ":2:24: error: cannot write through read-only pointer '@T'; use '@!T' for mutable."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, struct_lit_init_assign)
{
	const pair<string, string> cases[] = {
		{"error_441_struct_lit_to_borrow.pa", ":4:1: error: a struct literal cannot be given to a borrow '@T'; write to its '[0]' to copy into the struct it points to."},
		{"error_442_struct_lit_init_borrow.pa", ":3:1: error: a struct literal cannot be given to a borrow '@T'; write to its '[0]' to copy into the struct it points to."},
		{"error_443_struct_lit_to_readonly_elem.pa", ":2:16: error: cannot write through read-only pointer '@T'; use '@!T' for mutable."},
		{"error_444_struct_lit_assign_count.pa", ":3:1: error: struct 'V' has 2 fields but its literal has 3 values."},
		{"error_445_struct_lit_ptr_permission.pa", ":5:2: error: cannot bind a read-only pointer '@T' to a mutable pointer '@!T'."},
		{"error_446_struct_lit_transfer.pa", ":3:1: error: '->>' needs a source that owns its value: an owning variable, an owned field or element, a call result, or a pointer viewed as an owner ('p as T')."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, named_ret_struct_redecl)
{
	const pair<string, string> cases[] = {
		{"error_447_named_ret_struct_redecl.pa", ":3:2: error: Variable 'p' is already declared."},
		{"error_448_named_ret_struct_nested_decl.pa", ":4:3: error: Variable 'p' is already declared."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, struct_init_from_c_ptr_ret)
{
	// A C pointer return has no owner to take over, unlike a Palan struct return.
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_450_struct_init_from_c_ptr_ret.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa.find(":3:1: error: a 'tm' variable can only be initialized from a call that returns a 'tm' (a Palan function, or a C function returning it by value)."), string::npos) << sa;
}

TEST(sa_error, struct_init_other_struct_ret)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_451_struct_init_other_struct_ret.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa.find(":4:1: error: cannot copy 'Q' into 'P'"), string::npos) << sa;
}

TEST(sa_error, return_arr_lit_non_struct)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_452_return_arr_lit_non_struct.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa.find(":1:28: error: an array literal can only be used as"), string::npos) << sa;
}

TEST(sa_error, return_struct_lit_field_count)
{
	cleanTestEnv();
	string ast_out = "out/test.ast.json";
	ASSERT_EQ(execTestCommand(
		"palan-gen-ast ../test/testdata/sa/error_453_return_struct_lit_field_count.pa -o " + ast_out), "");
	string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
	ASSERT_NE(sa.find(":2:24: error: struct 'P' has 2 fields but its literal has 1 values."), string::npos) << sa;
}

TEST(sa_error, ptr_ptr_field_chain)
{
	const pair<string, string> cases[] = {
		{"error_538_ptr_ptr_field_chain.pa", ":4:11: error: field access on non-struct variable."},
		{"error_539_c_ptr_ptr_field_chain.pa", ":3:11: error: field access on non-struct variable."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, ptr_inner_permission)
{
	const string upgrade = "error: cannot bind a read-only pointer '@T' to a mutable pointer '@!T'.";
	const string narrowing = "error: cannot bind '@!@!int32' to '@!@int32': "
		"a pointer reached through a mutable pointer '@!' must keep its permission.";
	const pair<string, string> cases[] = {
		{"error_540_ptr_inner_upgrade.pa", ":4:1: " + upgrade},
		{"error_541_ptr_inner_narrowing.pa", ":4:1: " + narrowing},
		{"error_542_ptr_ptr_field_inner_upgrade.pa", ":3:1: " + upgrade},
		{"error_543_c_ptr_inner_narrowing.pa", ":5:1: " + narrowing},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, func_ptr)
{
	const string sigType = " cannot be a parameter or return type of a function pointer;";
	const pair<string, string> cases[] = {
		{"error_599_mutable_func_ptr.pa",
		 ":1:1: error: a function pointer is read-only; write '@func(...)', not '@!func(...)'."},
		{"error_600_func_ptr_embed_param.pa", ":2:1: error: 'embed'" + sigType},
		{"error_601_func_ptr_unsized_arr_param.pa", ":1:1: error: 'array'" + sigType},
		{"error_602_func_ptr_keep_outside_cast.pa",
		 ":3:1: error: '_' keeps a type only in a function type a function pointer is cast to."},
		{"error_603_variadic_func_value.pa",
		 ":2:27: error: function 'printf' cannot be used as a function pointer: it takes variable arguments."},
		{"error_604_syscall_func_value.pa",
		 ":2:27: error: function 'wr' cannot be used as a function pointer: it is a syscall."},
		// A function owning a parameter or its return frees or hands over what a borrow would not.
		{"error_605_owned_param_func_value.pa", ":3:1: error: cannot convert '@func(P)' to '@func(@P)'."},
		{"error_606_owned_ret_func_value.pa", ":3:1: error: cannot convert '@func() -> P' to '@func() -> @P'."},
		{"error_607_ambiguous_func_ptr_call.pa",
		 ":5:1: error: call to 'f3' is ambiguous: it names both a function pointer and a function."},
		{"error_608_ambiguous_func_ptr_field_call.pa",
		 ":4:1: error: call to 'run' is ambiguous: it names both a function pointer and a function."},
		{"error_609_func_ptr_permission.pa",
		 ":2:1: error: cannot convert '@func(@!int32) -> int32' to '@func(@int32) -> int32'."},
		{"error_610_func_ptr_arg_count.pa", ":3:1: error: function 'f' takes 1 argument(s), but 2 given."},
		{"error_685_func_ptr_c_func_call.pa",
		 ":3:1: error: call to 'abs' is ambiguous: it names both a function pointer and a function."},
		{"error_686_method_on_incomplete_struct.pa", ":3:1: error: Undefined function 'foo'."},
		{"error_687_method_on_non_func_ptr_field.pa", ":3:11: error: Undefined function 'n'."},
		{"error_694_func_ptr_param_count.pa",
		 ":3:1: error: cannot convert '@func(int32) -> int32' to '@func(int32, int32) -> int32'."},
		{"error_1214_func_ptr_arr_size.pa", ":2:1: error: cannot convert '@func([4]int32)' to '@func([3]int32)'."},
		{"error_1215_func_ptr_ret_arr_size.pa", ":2:1: error: cannot convert '@func() -> [3]int32' to '@func() -> [4]int32'."},
		{"error_1216_func_ptr_borrowed_elems.pa", ":3:1: error: cannot convert '@func([+]P)' to '@func([+]@P)'."},
		{"error_1217_func_ptr_dict_borrowed_elems.pa", ":3:1: error: cannot convert '@func(@![\"\"]P)' to '@func(@![\"\"]@P)'."},
		{"error_1218_func_ptr_arr_for_ptr.pa", ":2:1: error: cannot convert '@func(@[3]int32)' to '@func(@int32)'."},
		{"error_1219_func_ptr_nested_arr_size.pa", ":2:1: error: cannot convert '@func(@func([4]int32))' to '@func(@func([3]int32))'."},
		{"error_1220_func_ptr_field_arr_size.pa", ":3:22: error: cannot convert '@func([4]int32)' to '@func([3]int32)'."},
		{"error_1221_func_ptr_arr_borrow_permission.pa", ":2:1: error: cannot convert '@func(@![3]int32)' to '@func(@[3]int32)'."},
		{"error_1222_func_ptr_arr_borrow_size.pa", ":2:1: error: cannot convert '@func(@[4]int32)' to '@func(@[3]int32)'."},
		{"error_1223_func_ptr_arr_borrow_ret_size.pa", ":2:1: error: cannot convert '@func(@[3]int32) -> @[3]int32' to '@func(@[3]int32) -> @[4]int32'."},
		{"error_1224_func_ptr_rows.pa", ":2:1: error: cannot convert '@func(@[3]int32)' to '@func(@[4]int32)'."},
		{"error_1225_func_ptr_varr_borrow_permission.pa", ":2:1: error: cannot convert '@func(@![+]int32)' to '@func(@[+]int32)'."},
		{"error_1226_func_ptr_dict_permission.pa", ":2:1: error: cannot convert '@func(@[\"\"]int32) -> @[\"\"]int32' to '@func(@[\"\"]int32) -> @![\"\"]int32'."},
		{"error_1227_func_ptr_owned_dict.pa", ":2:1: error: cannot convert '@func(@![\"\"]int32)' to '@func([\"\"]int32)'."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

// Storage of the function's own, reached through owners alone.
TEST(sa_error, return_own_borrow)
{
	const pair<string, string> cases[] = {
		{"error_1350_return_own_struct.pa", ":3:23: error: a borrow of the storage of 'l' cannot be returned; it ends with the function."},
		{"error_1351_return_own_field_elem.pa", ":3:28: error: a borrow of the storage of 'l' cannot be returned; it ends with the function."},
		{"error_1352_return_own_frame_embed.pa", ":3:24: error: a borrow of the storage of 'l' cannot be returned; it ends with the function."},
		{"error_1353_return_own_dict_elem.pa", ":3:23: error: a borrow of the storage of 'l' cannot be returned; it ends with the function."},
		{"error_1354_return_own_prim.pa", ":3:35: error: a borrow of the storage of 'a' cannot be returned; it ends with the function."},
		{"error_1355_return_own_param.pa", ":3:21: error: a borrow of the storage of 'p' cannot be returned; it ends with the function."},
		{"error_1356_return_own_cast.pa", ":3:26: error: a borrow of the storage of 'l' cannot be returned; it ends with the function."},
		{"error_1357_return_own_varr_elem.pa", ":3:26: error: a borrow of the storage of 'v' cannot be returned; it ends with the function."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/1358_return_reached_borrow.pa -o out/test.ast.json"), "");
	ASSERT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

// A borrow carries where it points through what holds it.
TEST(sa_error, return_own_borrow_held)
{
	auto own = [](const string& at, const string& name) {
		return at + ": error: a borrow of the storage of '" + name + "' cannot be returned; it ends with the function.";
	};
	const pair<string, string> cases[] = {
		{"error_1481_return_borrow_var.pa", own(":2:38", "loc")},
		{"error_1482_return_struct_holding.pa", own(":3:42", "loc")},
		{"error_1483_return_is_bound.pa", own(":4:47", "u")},
		{"error_1484_return_for_elem.pa", own(":3:40", "a")},
		{"error_1485_return_both_branches.pa", own(":2:67", "l1")},
		{"error_1486_return_borrow_as.pa", own(":2:41", "loc")},
		{"error_1487_return_borrow_elem.pa", own(":2:50", "loc")},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/380_return_borrow_origins.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

TEST(sa_error, ret_param)
{
	const pair<string, string> cases[] = {
		{"error_1488_ret_param_return_value.pa", ":2:22: error: a function declared '-> p' returns 'p'; write 'return;'."},
		{"error_1489_ret_param_given.pa", ":2:25: error: 'p' cannot be given away: the function is declared '-> p' and returns it."},
		{"error_1490_ret_param_given_arg.pa", ":3:25: error: 'p' cannot be given away: the function is declared '-> p' and returns it."},
		{"error_1491_ret_param_rebound.pa", ":2:29: error: 'p' cannot be rebound: the function is declared '-> p' and returns what it was given."},
		{"error_1492_ret_param_variadic.pa", ":1:1: error: '-> v': a variadic parameter cannot be returned itself."},
		// The result points where its argument does.
		{"error_1493_return_ret_param_own.pa", ":3:25: error: a borrow of the storage of 'loc' cannot be returned; it ends with the function."},
		{"error_1494_ret_param_temp.pa", ":5:11: error: 'r' points into a temporary freed at the end of its statement."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
	cleanTestEnv();
	json sa = run_sa("../test/testdata/sa/381_ret_param.pa");
	ASSERT_TRUE(sa.contains("functions"));
	for (auto& fn : sa["functions"])
		EXPECT_FALSE(fn.contains("ret-param")) << fn["name"];
	EXPECT_EQ(sa.dump().find("_origins"), string::npos);
}

TEST(sa, aliased_arg_warning)
{
	auto warning = [](const string& at, const string& lent, const string& inside) {
		return at + ": warning: the call is given '" + lent + "' and '" + inside + "', which points inside it, "
		       "so it may move what '" + inside + "' points to. [aliased_arg]";
	};
	const pair<string, string> cases[] = {
		{"382_warn_aliased_arg.pa", warning(":4:1", "@!v", "@!v[0]")},
		{"383_warn_aliased_arg_owner.pa", warning(":5:1", "@!s", "@s.ps[0]")},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_EQ(sa.rfind(":", 0), 0u) << file << ": " << sa;
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
		EXPECT_EQ(count(sa.begin(), sa.end(), '\n'), 1) << file << ": " << sa;
	}
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/384_aliased_arg_silenced.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

// A struct copied into an element or a field, or received among several
// values, holds the borrows it was copied with until they are replaced.
TEST(sa_error, copied_struct_borrow)
{
	auto kept = [](const string& at, const string& shown) {
		return at + ": error: '" + shown + "' still points into the storage of 't' when the function returns; it ends with the function.";
	};
	const string own = ": error: a borrow of the storage of 't' cannot be returned; it ends with the function.";
	auto maybe = [](const string& at, const string& shown) {
		return at + ": warning: '" + shown + "' may point into 't', freed at the end of its scope. [maybe_freed]";
	};
	const pair<string, string> cases[] = {
		{"error_1815_copied_to_elem.pa", kept(":2:1", "e[0].name")},
		{"error_1816_copied_to_field.pa", ":9:2" + own},
		{"error_1817_copied_elem_freed.pa", ":5:9: error: 'e[0].name' points into 't', freed at the end of its scope."},
		{"error_1818_copied_field_below.pa", ":8:2" + own},
		{"error_1819_copied_any_elem.pa", maybe(":7:2", "q")},
		{"error_1820_copied_to_any_elem.pa", maybe(":8:2", "e")},
		{"error_1821_tapple_struct_var.pa", maybe(":8:2", "q")},
		{"error_1822_tapple_struct_elem.pa", maybe(":3:1", "e[0]")},
		{"error_1824_chain_tapple_temp.pa", ":9:9: warning: 'q.name' may point into a temporary freed at the end of its statement. [maybe_freed]"},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/1823_copied_borrow_replaced.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

TEST(sa_error, use_after_freed)
{
	auto freed = [](const string& at, const string& borrow, const string& var) {
		return at + ": error: '" + borrow + "' points into '" + var + "', freed at the end of its scope.";
	};
	const pair<string, string> cases[] = {
		{"error_1495_freed_scope_end.pa", freed(":4:11", "p", "s")},
		{"error_1496_freed_named_return.pa", ":2:1: error: a borrow of the storage of 'loc' cannot be returned; it ends with the function."},
		{"error_1497_freed_take_over.pa", freed(":5:11", "p", "b")},
		// The next iteration reaches the use with what the body left.
		{"error_1498_freed_next_iteration.pa", freed(":5:25", "q", "t")},
		{"error_1499_freed_break.pa", freed(":4:11", "q", "t")},
		{"error_1500_freed_return_inner.pa", freed(":2:42", "b", "t")},
		{"error_1518_dict_value_freed.pa", freed(":7:11", "d[\"k\"]", "x")},
		// A literal's borrows are followed where it is written.
		{"error_1537_arr_lit_borrow_freed.pa", freed(":4:11", "a[0]", "s")},
		{"error_1538_struct_lit_borrow_freed.pa", freed(":6:11", "r.p", "s")},
		{"error_1561_dict_lit_borrow_freed.pa", freed(":4:11", "d[\"a\"]", "s")},
		{"error_1562_dict_lit_var_borrow_freed.pa", freed(":4:11", "d[\"a\"]", "s")},
		{"error_1563_struct_dict_lit_borrow_freed.pa", freed(":5:11", "h.m[\"a\"]", "s")},
		{"error_1566_returned_arr_borrow_freed.pa", freed(":5:8", "r", "k")},
		// Read through a borrow of what holds it.
		{"error_1568_arr_through_borrow_freed.pa", freed(":5:11", "r[0]", "x")},
		{"error_1569_struct_through_borrow_freed.pa", freed(":6:11", "r.p", "x")},
		{"error_1570_dict_through_borrow_freed.pa", freed(":5:11", "r[\"a\"]", "x")},
		{"error_1571_ret_param_through_borrow_freed.pa", freed(":6:11", "r[0]", "x")},
		{"error_1572_loop_through_borrow_freed.pa", freed(":9:5", "r.p", "x")},
		// Stored through a writable borrow into where it points.
		{"error_1576_thru_writable_freed.pa", freed(":5:11", "h.p", "x")},
		{"error_1577_thru_writable_elem_freed.pa", freed(":4:11", "e[0]", "x")},
		{"error_1578_thru_writable_lit_freed.pa", freed(":5:11", "h.p", "x")},
		// A record replaces those above it, as a parameter's own.
		{"error_1581_param_field_freed.pa", freed(":5:11", "h.p", "x")},
		{"error_1582_param_thru_writable_freed.pa", freed(":6:11", "h.p", "x")},
		// A call lent storage may read the borrows it holds.
		{"error_1584_lend_holder_freed.pa", freed(":6:3", "h", "x")},
		{"error_1585_lend_holder_arr_freed.pa", freed(":5:3", "e", "x")},
		// A borrow parameter's copy points where it does.
		{"error_1588_param_copy_freed.pa", freed(":5:12", "c[0]", "x")},
		// Below a part of a part: a literal's item, and a value stored in a dictionary.
		{"error_1604_nested_lit_item_freed.pa", freed(":6:11", "a[0]", "r")},
		{"error_1605_nested_struct_lit_freed.pa", freed(":7:11", "h.p", "r")},
		{"error_1606_nested_dict_store_freed.pa", freed(":6:11", "d[\"k\"]", "x")},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

// What cannot run reads nothing.
TEST(sa, freed_read_unreachable)
{
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/1651_freed_read_unreachable.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

// A field's initializer may be an array literal of borrows.
TEST(sa, field_init_borrow_arr)
{
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/1540_field_init_borrow_arr.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

TEST(sa, maybe_freed_warning)
{
	auto warning = [](const string& at, const string& borrow, const string& var) {
		return at + ": warning: '" + borrow + "' may point into "
		       + (var.empty() ? string("a temporary freed at the end of its statement")
		                      : "'" + var + "', freed at the end of its scope") + ". [maybe_freed]";
	};
	const pair<string, vector<string>> cases[] = {
		{"385_warn_temp_borrow_decl.pa", {warning(":6:11", "p", "")}},
		{"386_warn_lit_arg_borrow.pa", {warning(":5:11", "q", "")}},
		{"387_warn_chain_borrow.pa", {warning(":5:11", "p", "")}},
		{"388_warn_temp_borrow_assign.pa", {warning(":7:11", "p", "")}},
		{"389_warn_temp_borrow_return.pa", {warning(":5:29", "the returned value", "")}},
		{"390_warn_temp_borrow_field.pa", {warning(":8:11", "h.p", "")}},
		{"391_warn_temp_borrow_slot.pa", {warning(":7:11", "arr[0]", "")}},
		{"392_warn_temp_borrow_nested.pa", {warning(":6:11", "p", "")}},
		{"393_warn_temp_borrow_prim.pa", {warning(":7:11", "x", "")}},
		{"394_warn_temp_borrow_tapple.pa", {warning(":7:11", "p", "")}},
		// A chain evaluated first gives the call temps released after the statement.
		{"1662_warn_chain_tapple.pa", {warning(":6:11", "r", "")}},
		// Passing a received value on to its target is no use of it.
		{"1663_warn_tapple_assign_temp.pa", {warning(":8:11", "r", "")}},
		{"395_warn_freed_one_branch.pa", {warning(":6:11", "q", "t")}},
		{"396_warn_freed_struct_result.pa", {warning(":7:11", "x.f", "")}},
		{"397_warn_freed_return.pa", {warning(":4:45", "b", "loc"), warning(":5:75", "b", "loc"),
		                              warning(":6:63", "bs[0]", "loc")}},
		{"1539_arr_lit_borrow_maybe_freed.pa", {warning(":8:11", "b[1]", "s"), warning(":11:5", "k.ps[0]", "s")}},
		// A call given a dictionary may store the borrows it holds.
		{"1564_dict_arg_borrow_maybe_freed.pa", {warning(":7:11", "h.p", "s")}},
		// A returned borrow may be one its argument holds.
		{"1565_returned_held_borrow_maybe_freed.pa", {warning(":14:11", "ra", "s"), warning(":14:18", "rd", "s"),
		                                              warning(":14:25", "rh", "s")}},
		{"1567_returned_arr_borrow_maybe_freed.pa", {warning(":4:11", "r", "j")}},
		{"1573_through_borrow_maybe_freed.pa", {warning(":6:11", "r[0]", "x")}},
		// What push adds is an element at an index known only at run time.
		// The caller finds what is stored where '@!h' points when the function returns too.
		{"1583_record_below_maybe_freed.pa", {warning(":7:11", "h.p", "x"), warning(":5:1", "h.p", "x"),
		                                      warning(":14:11", "e[0]", "x"), warning(":14:20", "k.p", "x")}},
		{"1586_lend_holder_maybe_freed.pa", {warning(":11:7", "h", "x"), warning(":12:3", "t", "x")}},
		{"1587_param_index_store_maybe_freed.pa", {warning(":6:12", "a[1]", "x"), warning(":3:1", "a", "x"),
		                                           warning(":10:12", "a[0]", "x"), warning(":8:1", "a", "x")}},
		{"1589_index_store_own_holder_maybe_freed.pa", {warning(":14:11", "e[0]", "x")}},
		{"1580_thru_writable_maybe_freed.pa", {warning(":8:11", "h.p", "x"), warning(":8:19", "g.p", "x")}},
		{"1574_push_borrow_maybe_freed.pa", {warning(":5:11", "v[0]", "x"), warning(":5:20", "w[0]", "x"),
		                                     warning(":5:29", "s.vs[0]", "x"), warning(":5:41", "a[0][0]", "x")}},
		// A read at an index known only at run time may be any element.
		{"1596_index_read_maybe_freed.pa", {warning(":4:8", "b[i]", "x")}},
		{"1597_for_copy_maybe_freed.pa", {warning(":4:5", "r", "x")}},
		{"1598_for_borrow_maybe_freed.pa", {warning(":5:11", "b", "x"), warning(":5:25", "r", "x")}},
		{"1599_index_read_in_loop_maybe_freed.pa", {warning(":5:12", "b[i]", "x")}},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_EQ(sa.rfind(":", 0), 0u) << file << ": " << sa;
		for (auto& w : expected) EXPECT_NE(sa.find(w), string::npos) << file << ": " << sa;
		EXPECT_EQ(count(sa.begin(), sa.end(), '\n'), (long)expected.size()) << file << ": " << sa;
	}
	// Reaching an element of a borrow's field, or comparing the field with null, uses no
	// borrow the field holds, through a borrow as directly.
	for (const char* file : {"398_freed_not_used.pa", "1600_index_read_not_freed.pa",
	                         "1601_element_through_borrow_not_whole.pa", "1602_null_test_through_borrow.pa"}) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(string("palan-gen-ast ../test/testdata/sa/") + file + " -o out/test.ast.json"), "");
		EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "") << file;
	}
}

TEST(sa_error, use_after_changed)
{
	auto changed = [](const string& at, const string& borrow, const string& var) {
		return at + ": error: '" + borrow + "' points into '" + var + "', which has changed since, moving or freeing what it held.";
	};
	const pair<string, string> cases[] = {
		{"error_1501_changed_push.pa", changed(":5:11", "e", "v")},
		{"error_1502_changed_for_range.pa",
		 ":4:1: error: the 'for' over 'v' reads its next element after 'v' changed, moving or freeing its elements."},
		{"error_1503_changed_dict_remove.pa", changed(":5:11", "x", "d")},
		{"error_1504_changed_variant.pa", changed(":4:31", "xs", "j")},
		{"error_1505_changed_copy.pa", changed(":5:11", "e", "v")},
		{"error_1506_changed_transfer.pa", changed(":5:11", "e", "v")},
		{"error_1507_changed_through_borrow.pa", changed(":6:11", "e", "v")},
		{"error_1508_changed_param_elem.pa", changed(":5:12", "e", "v")},
		{"error_1509_changed_values_borrow.pa", changed(":5:11", "a", "v")},
		{"error_1510_changed_given_owner_freed.pa", ":5:11: error: 'e' points into 'w', freed at the end of its scope."},
		{"error_1511_changed_through_struct_borrow.pa", changed(":7:11", "e", "s")},
		{"error_1519_dict_value_changed.pa", changed(":7:11", "d[\"k\"]", "a")},
		{"error_1579_thru_writable_changed.pa", changed(":7:11", "h.p", "v")},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa, maybe_changed_warning)
{
	auto warning = [](const string& at, const string& borrow, const string& var) {
		return at + ": warning: '" + borrow + "' may point into '" + var
		       + "', which may have changed since, moving or freeing what it held. [maybe_freed]";
	};
	const pair<string, string> cases[] = {
		{"399_warn_changed_call.pa", warning(":6:11", "e", "v")},
		{"400_warn_changed_dict_put.pa", warning(":5:11", "x", "d")},
		{"401_warn_changed_index.pa", warning(":6:11", "e", "v")},
		{"402_warn_changed_call_result.pa", warning(":6:11", "p", "v")},
		{"403_warn_changed_given_to_call.pa", warning(":6:11", "e", "s")},
		{"1575_push_borrow_maybe_changed.pa", warning(":6:11", "b[0]", "c")},
		{"404_warn_aliased_values.pa", ":4:1: warning: the call is given '@!v' and 'v', which points inside it, "
		                               "so it may move what 'v' points to. [aliased_arg]"},
		{"406_warn_changed_for_range.pa", ":5:1: warning: the 'for' over 'v' reads its next element after 'v' "
		                                  "may have changed, moving or freeing its elements. [maybe_freed]"},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o out/test.ast.json"), "");
		string sa = execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json");
		EXPECT_EQ(sa.rfind(":", 0), 0u) << file << ": " << sa;
		EXPECT_NE(sa.find(expected), string::npos) << file << ": " << sa;
		EXPECT_EQ(count(sa.begin(), sa.end(), '\n'), 1) << file << ": " << sa;
	}
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/405_changed_not_used.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
	// A borrow of a global's field outlives the function.
	cleanTestEnv();
	ASSERT_EQ(execTestCommand("palan-gen-ast ../test/testdata/sa/407_return_global_field_borrow.pa -o out/test.ast.json"), "");
	EXPECT_EQ(execTestCommand("palan-sa out/test.ast.json -o out/test.sa.json"), "");
}

TEST(sa_error, frame_var)
{
	const pair<string, string> cases[] = {
		{"error_620_frame_prim.pa", ":2:1: error: '$' on a variable applies only to a struct or an array, not 'int32'."},
		{"error_621_frame_ptr.pa", ":2:1: error: '$' on a variable applies only to a struct or an array, not '@P'."},
		{"error_622_frame_arr_size.pa", ":2:1: error: the size of stack array 'a' must be a compile-time constant."},
		{"error_623_return_frame_arr.pa", ":3:5: error: stack array 'a' cannot be returned; its storage ends with the function."},
		// A stack variable doesn't own its storage, so it has nothing to give away.
		{"error_624_transfer_frame_struct.pa", ":5:1: error: '->>' needs a source that owns its value"},
		{"error_625_transfer_frame_arr.pa", ":4:1: error: '->>' needs a source that owns its value"},
		{"error_626_frame_embed_owning.pa", ":3:1: error: cannot embed 'Q' with '$': it owns storage of its own; use 'Q' without '$'."},
		{"error_663_tapple_frame_prim.pa", ":2:1: error: '$' on a variable applies only to a struct or an array, not 'int32'."},
		{"error_664_tapple_frame_arr.pa", ":3:1: error: cannot copy '[?]int32' into '[3]int32'"},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, expr_rooted_access)
{
	const pair<string, string> cases[] = {
		{"error_646_call_owned_struct_field.pa", ":3:11: error: a struct or array returned by a call has no owner to access it through"},
		{"error_647_call_owned_struct_field_write.pa", ":3:6: error: a struct or array returned by a call has no owner to access it through"},
		{"error_648_c_byval_struct_field.pa", ":2:17: error: a struct or array returned by a call has no owner to access it through"},
		{"error_649_call_temp_borrow_field.pa", ":4:11: error: a borrow returned by a call given a temporary struct may point to that struct"},
		{"error_650_readonly_cast_field_write.pa", ":4:7: error: cannot write through read-only pointer '@T'"},
		{"error_651_readonly_cast_index_write.pa", ":3:1: error: cannot write through read-only pointer '@T'"},
		{"error_652_call_prim_field.pa", ":2:11: error: field access on non-struct variable."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, literal_conversion)
{
	const string noCopy = "error: cannot copy '@uint8' into 'text'";
	const string borrowed = "error: a literal converted to 'text' is a temporary value with no owner to borrow from";
	const pair<string, string> cases[] = {
		{"error_987_literal_no_conversion.pa", ":2:1: " + noCopy},
		{"error_988_literal_conversion_needs_args.pa", ":3:1: " + noCopy},
		{"error_989_literal_conversion_ambiguous.pa", ":4:10: error: Ambiguous function call 'text': it can mean text(@[]uint8), text(@[]uint8, int32 = 0)."},
		{"error_990_literal_to_writable.pa", ":4:1: error: cannot convert '@uint8' to '@!text'."},
		{"error_991_literal_as_struct.pa", ":3:10: error: cannot cast to 'text'"},
		{"error_992_literal_borrowed_var.pa", ":3:11: " + borrowed},
		{"error_995_literal_borrowed_return.pa", ":3:28: " + borrowed},
		{"error_996_literal_borrowed_assign.pa", ":5:1: " + borrowed},
		{"error_993_literal_conversion_overloads.pa", ":7:1: error: Ambiguous function call 'f': it can mean f(@other), f(@text)."},
		{"error_994_literal_no_conversion_arg.pa", ":8:1: error: cannot convert '@uint8' to '@text'."},
		{"error_1092_numeric_no_conversion.pa", ":2:1: error: cannot copy 'int64' into 'big'"},
		{"error_1093_numeric_conversion_ambiguous.pa", ":4:9: error: Ambiguous function call 'big': it can mean big(int32), big(int16)."},
		{"error_1094_numeric_borrowed_var.pa", ":3:10: error: a literal converted to 'big' is a temporary value"},
		{"error_1095_numeric_var_expr.pa", ":4:1: error: cannot copy 'int64' into 'big'"},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa, error_copy_func)
{
	const string sig = "error: '->' must be 'func ->(@T src, @!T dst)' of one struct T, with no defaults and no return value.";
	const string place = "error: '->' is part of its type's definition: it is defined at the top level of the module "
	                     "defining the struct, not of a C struct or of another module's.";
	const pair<string, string> cases[] = {
		{"error_1009_copy_func_ret.pa", ":2:1: " + sig},
		{"error_1010_copy_func_read_only_dst.pa", ":2:1: " + sig},
		{"error_1011_copy_func_two_types.pa", ":3:1: " + sig},
		{"error_1050_copy_func_by_value.pa", ":2:1: " + sig},
		{"error_1051_copy_func_no_params.pa", ":2:1: " + sig},
		{"error_1052_copy_func_arrays.pa", ":2:1: " + sig},
		{"error_1012_copy_func_exported.pa", ":2:1: error: '->' is not exported: it comes with its type wherever the type goes."},
		{"error_1013_copy_func_nested.pa", ":3:2: " + place},
		{"error_1014_copy_func_c_struct.pa", ":2:1: " + place},
		{"error_1015_copy_func_other_module.pa", ":2:1: " + place},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		// An import is looked for where the work tree keeps its AST.
		genModuleAst("../test/testdata/sa/lib_sa_copy_func.pa");
		string ast_out = moduleAstPath("../test/testdata/sa/" + file);
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa, error_append)
{
	const string firstParam = "error: the first parameter of operator function '<<' must be a writable borrow '@!T' of a struct.";
	const string ret = "error: operator function '<<' must return '@!A', the type of its first parameter, so that '<<' chains.";
	const string temp = "error: the left operand of '<<' must be a variable, a field or an element, a '@!' borrow, "
	                    "or a call returning '@!T'";
	const pair<string, string> cases[] = {
		{"error_997_append_func_read_only.pa", ":2:1: " + firstParam},
		{"error_998_append_func_no_struct_first.pa", ":2:1: " + firstParam},
		{"error_999_append_func_no_ret.pa", ":2:1: " + ret},
		{"error_1000_append_func_ret_value.pa", ":2:1: " + ret},
		{"error_1001_append_func_ret_other.pa", ":3:1: " + ret},
		{"error_1002_append_func_writable_operand.pa",
		 ":2:1: error: parameter 'x' of operator function '<<' cannot be '@!': an operand is never passed for writing."},
		{"error_1003_append_read_only.pa", ":5:1: error: '<<' cannot append through a read-only borrow '@T'."},
		{"error_1004_append_to_returned.pa", ":4:1: " + temp},
		{"error_1005_append_to_operator_result.pa", ":6:1: " + temp},
		{"error_1006_append_not_struct.pa", ":4:1: error: '<<' appends to a struct, not to 'int32'; the left shift is '<<<'."},
		{"error_1007_append_varr.pa", ":4:1: error: '<<' appends to a struct, not to '[+]int32'; the left shift is '<<<'."},
		{"error_1008_append_no_func.pa", ":3:1: error: No operator function '<<' takes (@!A, int64)."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		string ast_out = "out/test.ast.json";
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, hidden_fields)
{
	const string priv = "error: the field 'secret' of 'box' is private to the module defining 'box'.";
	auto ro = [](const string& field) {
		return "error: the field '" + field + "' of 'box' is read-only outside the module defining 'box', "
		       "and so is anything reached through it.";
	};
	auto marker = [](const string& m, const string& field) {
		return "error: '" + m + "' on the field '" + field + "' needs an exported struct ('export type'): "
		       "the boundary is the module defining it.";
	};
	const pair<string, string> cases[] = {
		{"error_1030_private_field_read.pa", ":3:11: " + priv},
		{"error_1031_private_field_write.pa", ":3:1: " + priv},
		{"error_1032_readonly_field_write.pa", ":3:1: " + ro("n")},
		{"error_1033_readonly_field_borrow.pa", ":3:15: " + ro("n")},
		{"error_1034_readonly_field_push.pa", ":3:1: " + ro("items")},
		{"error_1035_readonly_field_elem.pa", ":3:6: " + ro("items")},
		{"error_1036_readonly_field_nested.pa", ":3:6: " + ro("at")},
		{"error_1037_readonly_field_through_ptr.pa", ":3:6: " + ro("p")},
		{"error_1038_readonly_field_move_out.pa", ":3:16: " + ro("items")},
		{"error_1039_struct_lit_hidden.pa",
		 ":3:10: error: a struct literal of 'box' outside the module defining it cannot set the private field 'secret'."},
		{"error_1040_struct_lit_positional.pa",
		 ":3:15: error: 'box' has private or read-only fields: outside the module defining it, a struct literal of it names the fields it sets."},
		{"error_1041_field_access_not_exported.pa", ":1:1: " + marker("private", "x")},
		{"error_1042_field_access_block_type.pa", ":3:2: " + marker("readonly", "x")},
		{"error_1043_struct_lit_hidden_no_init.pa",
		 ":2:9: error: no struct literal of 'box' can be written outside the module defining it: its readonly field 'items' has no initializer."},
		{"error_1044_readonly_ptr_field_lend.pa", ":4:8: error: cannot bind a read-only pointer '@T' to a mutable pointer '@!T'."},
		{"error_1045_readonly_field_for_borrow.pa", ":3:12: " + ro("items")},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		genModuleAst("../test/testdata/sa/lib_sa_hidden.pa");
		string ast_out = moduleAstPath("../test/testdata/sa/" + file);
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}

TEST(sa_error, opaque_type)
{
	auto layout = [](const string& use) {
		return "error: " + use + " needs the contents of the opaque type 'Handle', which only a module able "
		       "to write their type knows.";
	};
	const pair<string, string> cases[] = {
		{"error_1057_opaque_contents.pa", ":1:1: error: an opaque type holds what a variable owns through one "
		 "pointer (a struct, an array of constant sizes or a '[+]T'), not 'int32'."},
		{"error_1058_opaque_no_init.pa", ":2:1: " + layout("a declaration without an initializer")},
		{"error_1059_opaque_copy.pa", ":3:1: " + layout("a copy")},
		{"error_1060_opaque_field.pa", ":3:11: error: 'Handle' is opaque and has no fields: its module reaches "
		 "the contents through 'as'."},
		{"error_1061_opaque_frame.pa", ":2:1: " + layout("'$'")},
		{"error_1062_opaque_sizeof.pa", ":2:11: " + layout("'sizeof'")},
		{"error_1063_opaque_convert.pa", ":3:14: error: an owned 'Handle' is converted only to or from its contents' "
		 "type, in a module able to write that type."},
		{"error_1645_opaque_convert_from.pa", ":5:16: error: an owned 'H' is converted only to or from its contents' "
		 "type, in a module able to write that type."},
		{"error_1646_opaque_convert_prim.pa", ":5:11: error: an owned 'H' is converted only to or from its contents' "
		 "type, in a module able to write that type."},
		{"error_1064_opaque_convert_copy.pa", ":4:1: error: an owned value converted between an opaque type and "
		 "its contents is given by a move: '<<=', '->>', '>>' or 'return'."},
		{"error_1152_opaque_convert_assign.pa", ":6:1: error: an owned value converted between an opaque type and "
		 "its contents is given by a move: '<<=', '->>', '>>' or 'return'."},
		{"error_1065_opaque_held_copy.pa", ":4:1: error: 'W' holds an opaque value, and copying one held in "
		 "another value is not supported in this version."},
		// Held by a struct laid out in place.
		{"error_1441_opaque_held_in_place_copy.pa", ":5:1: error: 'V' holds an opaque value"},
		{"error_1066_release_sig.pa", ":3:1: error: a 'release' function takes one owned opaque type of its "
		 "module and returns nothing."},
		{"error_1067_release_place.pa", ":2:1: error: a 'release' function is defined at the top level of the "
		 "module defining its opaque type."},
		{"error_1068_release_dup.pa", ":4:1: error: 'H' has another 'release' function; a type has one."},
	};
	for (auto& [file, expected] : cases) {
		cleanTestEnv();
		genModuleAst("../test/testdata/sa/lib_sa_opaque.pa");
		string ast_out = moduleAstPath("../test/testdata/sa/" + file);
		ASSERT_EQ(execTestCommand(
			"palan-gen-ast ../test/testdata/sa/" + file + " -o " + ast_out), "");
		string sa = execTestCommand("palan-sa " + ast_out + " -o out/test.sa.json");
		ASSERT_NE(sa.find(expected), string::npos) << file << ": " << sa;
	}
}
