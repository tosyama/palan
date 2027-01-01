cmake_minimum_required(VERSION 3.16)

# Apart from main, for the unit tester to link the same objects.
add_library(codegen-objs OBJECT
	PlnCodegenMessage.cpp
	PlnDeserialize.cpp
	PlnVCodeGen.cpp
	PlnVCodeGenExpr.cpp
	PlnVCodeGenCall.cpp
	PlnVTransform.cpp
	PlnVBranch.cpp
	PlnVDivide.cpp
	PlnVRange.cpp
	PlnVIndex.cpp
	PlnVPack.cpp
	PlnVUnroll.cpp
	PlnVCopy.cpp
	PlnVInline.cpp
	PlnRegAlloc.cpp
	PlnRegReload.cpp
	PlnX86CodeGen.cpp
	PlnX86Arith.cpp
	PlnX86Pack.cpp
	PlnX86Call.cpp
	PlnX86Mem.cpp
	PlnX86Target.cpp
)
add_executable(palan-codegen main.cpp)
target_link_libraries(palan-codegen PRIVATE codegen-objs)
palan_tool(palan-codegen)

option(OUTPUT_COVERAGE "Output coverage files.")

if (CMAKE_COMPILER_IS_GNUCXX)
	if (OUTPUT_COVERAGE)
		message("Coverage: ON")
		target_compile_options(codegen-objs PRIVATE --coverage)
		target_compile_options(palan-codegen PRIVATE --coverage)
		target_link_options(codegen-objs PUBLIC --coverage)
	endif()
endif()
