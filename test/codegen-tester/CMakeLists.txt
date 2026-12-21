cmake_minimum_required(VERSION 3.16)

enable_testing()

add_executable(codegen-tester basicTests.cpp errorTests.cpp
    ../../src/codegen/PlnRegAlloc.cpp ../../src/codegen/PlnRegReload.cpp
    ../../src/codegen/PlnX86Target.cpp)
target_link_libraries(codegen-tester PRIVATE GTest::gtest_main testbase)

include(GoogleTest)
