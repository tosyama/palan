cmake_minimum_required(VERSION 3.16)

add_executable(sa-unit-tester
    basicTests.cpp
    ../../src/semantic-anlyzr/PlnType.cpp
    ../../src/semantic-anlyzr/PlnSaTarget.cpp
)
target_include_directories(sa-unit-tester PRIVATE ../../src/semantic-anlyzr)
target_link_libraries(sa-unit-tester PRIVATE GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(sa-unit-tester)
