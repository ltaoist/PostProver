cmake_minimum_required(VERSION 3.20)
project(PostProver VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

option(POSTPROVER_BUILD_TESTS "Build the PostProver test suite" ON)

add_library(postprover_core STATIC
  src/core/xml.cpp
  src/core/config.cpp
  src/core/report_tree.cpp
  src/core/report_store.cpp
  src/core/runtime.cpp
  src/core/ppb.cpp
  src/core/ast_codec.cpp
  src/core/ast_view.cpp
  src/core/parse_store.cpp
  src/core/checkpoint.cpp
  src/core/run_state.cpp
  src/core/report_writer.cpp
  src/core/translation.cpp
  src/core/worker_pool.cpp
)
target_include_directories(postprover_core PUBLIC
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/src
)
if(WIN32)
  target_link_libraries(postprover_core PUBLIC)
endif()

add_library(postprover_lean STATIC
  src/lean/lexer.cpp
  src/lean/parser.cpp
  src/lean/parser_terms.cpp
)
target_include_directories(postprover_lean PUBLIC
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(postprover_lean PUBLIC postprover_core)

add_executable(postprover src/core/main.cpp)
target_link_libraries(postprover PRIVATE postprover_core)
add_custom_command(TARGET postprover POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/res
          $<TARGET_FILE_DIR:postprover>/res
)

function(add_postprover_plugin target output_name source)
  add_library(${target} MODULE ${source})
  set_target_properties(${target} PROPERTIES
    OUTPUT_NAME ${output_name}
    PREFIX ""
  )
  target_include_directories(${target} PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
  )
endfunction()

add_library(postprover_lean_analysis STATIC
  src/evaluators/lean_analysis.cpp
)
target_include_directories(postprover_lean_analysis PUBLIC
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(postprover_lean_analysis PUBLIC postprover_core)

add_postprover_plugin(postprover_lean_parser lean_parser src/lean/plugin.cpp)
target_link_libraries(postprover_lean_parser PRIVATE postprover_lean)

add_postprover_plugin(postprover_file_overview_evaluator file_overview_evaluator
  src/evaluators/file_overview.cpp)
add_postprover_plugin(postprover_namespaces_evaluator namespaces_evaluator
  src/evaluators/namespaces.cpp)
add_postprover_plugin(postprover_proof_chain_evaluator proof_chain_evaluator
  src/evaluators/proof_chain.cpp)
target_link_libraries(postprover_file_overview_evaluator PRIVATE postprover_lean_analysis)
target_link_libraries(postprover_namespaces_evaluator PRIVATE postprover_lean_analysis)
target_link_libraries(postprover_proof_chain_evaluator PRIVATE postprover_lean_analysis)

if(POSTPROVER_BUILD_TESTS)
  enable_testing()
  add_executable(postprover_tests
    tests/test_main.cpp
    tests/test_lexer.cpp
    tests/test_parser.cpp
    tests/test_report.cpp
    tests/test_ppb.cpp
    tests/test_parse_store.cpp
    tests/test_checkpoint.cpp
    tests/test_config.cpp
    tests/test_report_writer.cpp
    tests/test_translation.cpp
  )
  target_link_libraries(postprover_tests PRIVATE postprover_core postprover_lean)
  target_include_directories(postprover_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_compile_definitions(postprover_tests PRIVATE POSTPROVER_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  add_test(NAME postprover.unit COMMAND postprover_tests)
  add_test(NAME postprover.integration
    COMMAND postprover
      --config ${CMAKE_SOURCE_DIR}/config/math.xml
      --output-dir ${CMAKE_BINARY_DIR}/test-output
      --task primes
      --task pythagoras
      --quiet
  )
endif()
