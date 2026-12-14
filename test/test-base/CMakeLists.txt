cmake_minimum_required(VERSION 3.16)

add_library(testbase STATIC testBase.cpp)


# The tools of a coverage build run several times slower, so a command gets longer before it counts as hung.
if (OUTPUT_COVERAGE)
	target_compile_definitions(testbase PRIVATE PLN_COVERAGE_BUILD)
endif()
