cmake_minimum_required(VERSION 3.16)

enable_testing()

add_executable(c2ast-tester basicTests.cpp typeTests.cpp preprocessorTests.cpp errorTests.cpp)
target_link_libraries(c2ast-tester PRIVATE GTest::gtest_main testbase)

include(GoogleTest)
