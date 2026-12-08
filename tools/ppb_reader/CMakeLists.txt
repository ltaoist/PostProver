cmake_minimum_required(VERSION 3.20)
project(ppb_reader LANGUAGES CXX)

# Standalone, strictly read-only viewer for PostProver tmp workspaces.
# This is an independent CMake project: it does not modify or include the
# main PostProver CMakeLists.txt.  Configure it with:
#   cmake -S tools/ppb_reader -B build-ppb-reader -G "<generator>" -A x64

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

get_filename_component(PPB_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# Only the read-side core is compiled: ppb.cpp holds the read-only pack codec,
# ast_codec/ast_view decode trees, run_state.cpp reads run.state.  Nothing here
# can create or modify a tmp workspace.
add_library(ppb_reader_core STATIC
  ${PPB_SOURCE_ROOT}/src/core/ppb.cpp
  ${PPB_SOURCE_ROOT}/src/core/ast_codec.cpp
  ${PPB_SOURCE_ROOT}/src/core/ast_view.cpp
  ${PPB_SOURCE_ROOT}/src/core/run_state.cpp
)
target_include_directories(ppb_reader_core PUBLIC
  ${PPB_SOURCE_ROOT}/include
  ${PPB_SOURCE_ROOT}/src
)

include(FetchContent)
set(FLTK_BUILD_TEST OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FLUID OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FLTK_OPTIONS OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(fltk
  URL https://codeload.github.com/fltk/fltk/tar.gz/refs/tags/release-1.4.3
  URL_HASH SHA256=6A11C0BF91B7B193A87A1928C32A953F36D7DD4B65FEF3E9D0C40A51882F97A6
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(fltk)

# FLTK 1.4.3 redefines rint()/copysign() for Windows, but MSVC 19.4x+ ships
# them as intrinsics (error C2169).  Strip the shim before anything compiles.
if(MSVC)
  set(_fltk_math_header "${fltk_SOURCE_DIR}/FL/math.h")
  if(EXISTS "${_fltk_math_header}")
    file(READ "${_fltk_math_header}" _fltk_math)
    string(FIND "${_fltk_math}" "inline double copysign" _fltk_copysign_pos)
    if(NOT _fltk_copysign_pos EQUAL -1)
      string(REPLACE
        "inline double rint(double v) {return floor(v+.5);}\ninline double copysign(double a, double b) {return b<0 ? -a : a;}"
        "// Modern MSVC provides rint() and copysign() as intrinsics."
        _fltk_math "${_fltk_math}")
      file(WRITE "${_fltk_math_header}" "${_fltk_math}")
    endif()
  endif()
endif()

add_executable(ppb_reader
  src/main.cpp
  src/reader_model.cpp
)
set_target_properties(ppb_reader PROPERTIES WIN32_EXECUTABLE TRUE)
target_link_libraries(ppb_reader PRIVATE ppb_reader_core fltk)
