cmake_minimum_required(VERSION 3.16)

enable_testing()

add_executable(gen-ast-tester basicTests.cpp declTests.cpp errorTests.cpp genAstTestUtil.cpp)
target_link_libraries(gen-ast-tester PRIVATE GTest::gtest_main testbase)

include(GoogleTest)
