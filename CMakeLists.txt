cmake_minimum_required(VERSION 3.20)
project(cherimoya LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wsign-compare -Wshadow)
endif()

# finds LLVM through llvm-config, since distributions install it under prefixes cmake doesn't search, and LLVM only accepts its own major.minor
execute_process(COMMAND llvm-config --cmakedir OUTPUT_VARIABLE LLVM_CMAKE_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)
find_package(LLVM 21.1 REQUIRED CONFIG HINTS ${LLVM_CMAKE_DIR})

# LLVM's headers are marked SYSTEM so their warnings stay out of the build, and only the targets that use LLVM link it
add_library(cheri_llvm INTERFACE)
target_include_directories(cheri_llvm SYSTEM INTERFACE ${LLVM_INCLUDE_DIRS})
target_compile_definitions(cheri_llvm INTERFACE ${LLVM_DEFINITIONS})
target_link_libraries(cheri_llvm INTERFACE LLVM)

# the gdb printers are Python in a file of their own, which becomes a header holding its text as a raw string, made again whenever the file changes, where the text can't hold the string's closing delimiter
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/codegen/printers.py CHERI_GDB_PRINTERS)
if(CHERI_GDB_PRINTERS MATCHES "\\)py\"")
  message(FATAL_ERROR "src/codegen/printers.py can't contain )py\", which ends the raw string it's embedded in")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/codegen/printers.py)
configure_file(src/codegen/printers.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/printers.hpp @ONLY)

# the prelude is cherimoya in a file of its own, embedded the same way
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/prelude/prelude.moya CHERI_PRELUDE)
if(CHERI_PRELUDE MATCHES "\\)moya\"")
  message(FATAL_ERROR "src/prelude/prelude.moya can't contain )moya\", which ends the raw string it's embedded in")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/prelude/prelude.moya)
configure_file(src/prelude/prelude.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/prelude.hpp @ONLY)

# and so is every module of stdcheri, each named by its path under src, std.float for src/std/float.moya
file(GLOB_RECURSE CHERI_STD_MODULES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/std/*.moya)
set(CHERI_STDLIB "")
foreach(source ${CHERI_STD_MODULES})
  file(RELATIVE_PATH name ${CMAKE_CURRENT_SOURCE_DIR}/src ${source})
  string(REGEX REPLACE "\\.moya$" "" name ${name})
  string(REPLACE "/" "." name ${name})
  file(READ ${source} text)
  if(text MATCHES "\\)moya\"")
    message(FATAL_ERROR "${source} can't contain )moya\", which ends the raw string it's embedded in")
  endif()
  string(APPEND CHERI_STDLIB "    {\"${name}\", R\"moya(${text})moya\"},\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${source})
endforeach()
configure_file(src/std/stdlib.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/stdlib.hpp @ONLY)

# every file in docs/errors explains one code, and they're embedded as raw strings keyed by the file's name, so cheri guide works offline
file(GLOB CHERI_ERROR_DOCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/docs/errors/*.md)
set(CHERI_EXPLANATIONS "")
foreach(doc ${CHERI_ERROR_DOCS})
  get_filename_component(code ${doc} NAME_WE)
  file(READ ${doc} text)
  if(text MATCHES "\\)md\"")
    message(FATAL_ERROR "${doc} can't contain )md\", which ends the raw string it's embedded in")
  endif()
  string(APPEND CHERI_EXPLANATIONS "    {\"${code}\", R\"md(${text})md\"},\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${doc})
endforeach()
configure_file(src/diagnostics/explanations.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/explanations.hpp @ONLY)

add_library(cheri INTERFACE)
target_include_directories(cheri INTERFACE
    ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${CMAKE_CURRENT_SOURCE_DIR}/src/source
    ${CMAKE_CURRENT_SOURCE_DIR}/src/diagnostics
    ${CMAKE_CURRENT_SOURCE_DIR}/src/lexer
    ${CMAKE_CURRENT_SOURCE_DIR}/src/parser
    ${CMAKE_CURRENT_SOURCE_DIR}/src/modules
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sema
    ${CMAKE_CURRENT_SOURCE_DIR}/src/codegen
    ${CMAKE_CURRENT_SOURCE_DIR}/src/lsp
)

# the runtime every program and test binary links with, and the C entry point of each, a program's or a test binary's, whose paths are baked into cheri so builds work from any directory
add_library(cheri_rt STATIC runtime/runtime.c runtime/fp8.c)
add_library(cheri_rt_start STATIC runtime/start.c)
add_library(cheri_rt_test STATIC runtime/test.c)
add_executable(cheri_bin tools/cheri/main.cpp)
set_target_properties(cheri_bin PROPERTIES OUTPUT_NAME cheri)
target_link_libraries(cheri_bin PRIVATE cheri cheri_llvm)
target_compile_definitions(cheri_bin PRIVATE
  CHERI_RUNTIME="$<TARGET_FILE:cheri_rt>"
  CHERI_START="$<TARGET_FILE:cheri_rt_start>"
  CHERI_TEST="$<TARGET_FILE:cheri_rt_test>")
add_dependencies(cheri_bin cheri_rt cheri_rt_start cheri_rt_test)

option(CHERI_BUILD_TESTS "build the unit tests and the program tests" ON)
if(CHERI_BUILD_TESTS)
  include(FetchContent)
  FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.5.2
  )
  FetchContent_MakeAvailable(Catch2)

  enable_testing()
  # every unit test, where the runtime's FP8 conversions are compiled in directly, without the runtime's main, and checked against LLVM's APFloat, which is why the tests link LLVM
  add_executable(cheri_tests
    tests/unit/lexer/test_lexer.cpp
    tests/unit/parser/test_expressions.cpp
    tests/unit/parser/test_packs.cpp
    tests/unit/parser/test_types.cpp
    tests/unit/parser/test_statements.cpp
    tests/unit/parser/test_declarations.cpp
    tests/unit/parser/test_printer.cpp
    tests/unit/sema/test_scopes.cpp
    tests/unit/sema/test_functions.cpp
    tests/unit/sema/test_control.cpp
    tests/unit/sema/test_numbers.cpp
    tests/unit/sema/test_arrays.cpp
    tests/unit/sema/test_ownership.cpp
    tests/unit/sema/test_types.cpp
    tests/unit/sema/test_generics.cpp
    tests/unit/sema/test_protocols.cpp
    tests/unit/sema/test_diagnostics.cpp
    tests/unit/sema/test_modules.cpp
    tests/unit/runtime/test_fp8.cpp
    tests/unit/lsp/test_lsp.cpp
    runtime/fp8.c
  )
  target_link_libraries(cheri_tests PRIVATE cheri cheri_llvm Catch2::Catch2WithMain)

  list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
  include(Catch)
  # the unit tests, the programs in tests/run, and cheri test's own check are the basics, which every feature test needs to pass first, since a feature test checks itself with assert and = and runs under cheri test, so a broken basic would make its results mean nothing, and ctest leaves a feature test unrun when any of them fails
  catch_discover_tests(cheri_tests PROPERTIES FIXTURES_SETUP basics)

  # every program in tests/run is built with cheri and run, and its exit code checked against its first line
  file(GLOB RUN_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/run/*.moya)
  foreach(test ${RUN_TESTS})
    get_filename_component(name ${test} NAME_WE)
    add_test(NAME "Run: ${name}"
             COMMAND
    ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_test.sh
    $<TARGET_FILE:cheri_bin> ${test}
    ${CMAKE_CURRENT_BINARY_DIR}/run)
    set_tests_properties("Run: ${name}" PROPERTIES FIXTURES_SETUP basics)
  endforeach()

  # cheri test runs every .toya file under tests/test, which hold every outcome a test can have, and has to print exactly what tests/test/expected.out holds
  add_test(NAME "Test: cheri test"
           COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_test.sh $<TARGET_FILE:cheri_bin> tests/test tests/test/expected.out
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties("Test: cheri test" PROPERTIES FIXTURES_SETUP basics)

  # every .toya file in tests/features checks a part of the language, one test per behavior, run by cheri test once the basics pass
  file(GLOB FEATURE_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/features/*.toya)
  foreach(test ${FEATURE_TESTS})
    get_filename_component(name ${test} NAME_WE)
    add_test(NAME "Feature: ${name}"
             COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/feature_test.sh $<TARGET_FILE:cheri_bin> ${test})
    set_tests_properties("Feature: ${name}" PROPERTIES FIXTURES_REQUIRED basics)
  endforeach()

  # every program in tests/debug is built with debug info, which llvm-dwarfdump checks, and debugged in gdb when it's installed
  find_program(LLVM_DWARFDUMP llvm-dwarfdump HINTS ${LLVM_TOOLS_BINARY_DIR} REQUIRED)
  file(GLOB DEBUG_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/debug/*.moya)
  foreach(test ${DEBUG_TESTS})
    get_filename_component(name ${test} NAME_WE)
    add_test(NAME "Debug: ${name}"
             COMMAND
    ${CMAKE_CURRENT_SOURCE_DIR}/scripts/debug_test.sh
    $<TARGET_FILE:cheri_bin> ${test}
    ${CMAKE_CURRENT_BINARY_DIR}/debug ${LLVM_DWARFDUMP})
  endforeach()

  # every code has an explanation, every explanation a code, and the list of codes names them all
  add_test(NAME "Errors: every code explained"
           COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/codes_test.sh
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

  # every code's explanation in docs/errors has a wrong program, which has to report exactly that code, and a fixed one, which has to check clean
  foreach(doc ${CHERI_ERROR_DOCS})
    get_filename_component(code ${doc} NAME_WE)
    if(NOT code STREQUAL "README")
      add_test(NAME "Error: ${code}"
               COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/error_test.sh $<TARGET_FILE:cheri_bin> ${doc} ${CMAKE_CURRENT_BINARY_DIR}/errors)
      set_tests_properties("Error: ${code}" PROPERTIES FIXTURES_REQUIRED basics)
    endif()
  endforeach()

  # the tree-sitter grammar in tree-sitter has to parse every program under tests without an error and pass its corpus tests, which is skipped when its node_modules isn't installed
  add_test(NAME "Grammar: tree-sitter"
           COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/grammar_test.sh
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()
