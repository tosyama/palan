cmake_minimum_required(VERSION 3.16)

enable_testing()

add_executable(build-mgr-tester basicTests.cpp arrayTests.cpp structTests.cpp pointerTests.cpp cTests.cpp moduleTests.cpp libraryTests.cpp errorTests.cpp installTests.cpp buildMgrTestUtil.cpp)
target_link_libraries(build-mgr-tester PRIVATE GTest::gtest_main testbase)

include(GoogleTest)
