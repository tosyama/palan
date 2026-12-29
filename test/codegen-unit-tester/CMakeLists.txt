cmake_minimum_required(VERSION 3.16)

add_executable(codegen-unit-tester
    basicTests.cpp
    deserializeLowerTests.cpp
    inlineTests.cpp
    ../../src/codegen/PlnRegAlloc.cpp
    ../../src/codegen/PlnRegReload.cpp
    ../../src/codegen/PlnX86Target.cpp
    ../../src/codegen/PlnDeserialize.cpp
    ../../src/codegen/PlnVCodeGen.cpp
    ../../src/codegen/PlnVCodeGenExpr.cpp
    ../../src/codegen/PlnVCodeGenCall.cpp
    ../../src/codegen/PlnVTransform.cpp
    ../../src/codegen/PlnVBranch.cpp
    ../../src/codegen/PlnVDivide.cpp
    ../../src/codegen/PlnVRange.cpp
    ../../src/codegen/PlnVIndex.cpp
    ../../src/codegen/PlnVPack.cpp
    ../../src/codegen/PlnVUnroll.cpp
    ../../src/codegen/PlnVCopy.cpp
    ../../src/codegen/PlnVInline.cpp
    ../../src/codegen/PlnCodegenMessage.cpp
)
target_include_directories(codegen-unit-tester PRIVATE ../../src/codegen)
target_link_libraries(codegen-unit-tester PRIVATE GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(codegen-unit-tester)
