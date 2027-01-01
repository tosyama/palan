cmake_minimum_required(VERSION 3.16)

# The testers mostly wait for the tools they run, so optimizing them costs more
# time than it saves.
add_compile_options($<$<CONFIG:RelWithDebInfo>:-O0>)

add_subdirectory(test-base)
add_subdirectory(c2ast-tester)
add_subdirectory(gen-ast-tester)
add_subdirectory(sa-tester)
add_subdirectory(sa-unit-tester)
add_subdirectory(codegen-tester)
add_subdirectory(codegen-unit-tester)
add_subdirectory(build-mgr-tester)
add_subdirectory(std-tester)
