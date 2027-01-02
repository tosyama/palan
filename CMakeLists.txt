cmake_minimum_required(VERSION 3.16)
project(palanx)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/common/PlnDefs.h src/common/PlnVersion.h)
file(STRINGS src/common/PlnVersion.h PALAN_VERSION_LINE REGEX "#define PALAN_VERSION ")
string(REGEX REPLACE ".*\"(.*)\".*" "\\1" PALAN_VERSION "${PALAN_VERSION_LINE}")

file(STRINGS src/common/PlnDefs.h PALAN_TARGET_LINE REGEX "#define PALAN_TARGET ")
string(REGEX REPLACE ".*\"(.*)\".*" "\\1" PALAN_TARGET "${PALAN_TARGET_LINE}")
set(PALAN_BUILD_LIB_DIR ${CMAKE_BINARY_DIR}/lib/palan/dev)
set(PALAN_INSTALL_LIB_DIR lib/palan/${PALAN_VERSION})

function(palan_tool tool)
	set_target_properties(${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PALAN_BUILD_LIB_DIR}/tools)
	install(TARGETS ${tool} RUNTIME DESTINATION ${PALAN_INSTALL_LIB_DIR}/tools COMPONENT tools)
endfunction()

find_package(GTest REQUIRED CONFIG)
find_package(nlohmann_json 3.11 REQUIRED)
link_libraries(nlohmann_json::nlohmann_json)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

# Instrumented code of the headers of other libraries would be left out of the
# report, but each run of a tool would still write its counts.
if(CMAKE_COMPILER_IS_GNUCXX AND OUTPUT_COVERAGE)
	add_compile_options(-fprofile-filter-files=/src/)
endif()

add_subdirectory(src/gen-ast)

add_subdirectory(src/c2ast)

add_subdirectory(src/semantic-anlyzr)

add_subdirectory(src/codegen)

add_subdirectory(src/build-mgr)

add_subdirectory(src/std)

add_subdirectory(test)

set(PALAN_INSTALL_DOC_DIR share/doc/palan/${PALAN_VERSION})
install(FILES README.md LICENSE src/std/LICENSE-Unicode.txt DESTINATION ${PALAN_INSTALL_DOC_DIR} COMPONENT doc)
install(DIRECTORY doc DESTINATION ${PALAN_INSTALL_DOC_DIR} COMPONENT doc PATTERN Issues.md EXCLUDE)
install(DIRECTORY editor/vim/ DESTINATION share/vim/vimfiles COMPONENT vim)

