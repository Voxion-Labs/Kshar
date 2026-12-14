# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

cmake_minimum_required(VERSION 3.24)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _kshar_raw_version)
string(STRIP "${_kshar_raw_version}" KSHAR_VERSION)

project(Kshar
  VERSION "${KSHAR_VERSION}"
  DESCRIPTION "ML numerical resilience, silent data corruption, and hardware-stress experimentation lab"
  HOMEPAGE_URL "https://github.com/Voxion-Labs/Kshar"
  LANGUAGES C CXX
)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(SKBUILD)
  set(_kshar_is_skbuild TRUE)
  set(_kshar_default_python ON)
  set(_kshar_default_tests OFF)
  set(_kshar_default_cli OFF)
  set(_kshar_default_install OFF)
else()
  set(_kshar_is_skbuild FALSE)
  set(_kshar_default_python OFF)
  if(PROJECT_IS_TOP_LEVEL)
    set(_kshar_default_tests ON)
    set(_kshar_default_cli ON)
    set(_kshar_default_install ON)
  else()
    set(_kshar_default_tests OFF)
    set(_kshar_default_cli OFF)
    set(_kshar_default_install OFF)
  endif()
endif()

option(KSHAR_WERROR "Treat compiler warnings as errors" OFF)
option(KSHAR_BUILD_SHARED "Build kshar_core as a shared library" OFF)
option(KSHAR_BUILD_TESTS "Build Kshar C++ unit tests" ${_kshar_default_tests})
option(KSHAR_BUILD_CLI "Build standalone native kshar-cli" ${_kshar_default_cli})
option(KSHAR_BUILD_EXAMPLES "Build C and C++ embedding examples" OFF)
option(KSHAR_BUILD_BENCHMARKS "Build C++ latency benchmarks" OFF)
option(KSHAR_BUILD_PYTHON "Build nanobind Python extension module" ${_kshar_default_python})
option(KSHAR_ENABLE_INSTALL "Configure CMake install and export rules" ${_kshar_default_install})
option(KSHAR_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(KSHAR_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(KSHAR_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(KSHAR_ENABLE_FUZZING "Enable LibFuzzer targets (Clang only)" OFF)
option(KSHAR_ENABLE_LTO "Enable interprocedural optimization in Release builds" OFF)

list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(PlatformDetect)
include(CompilerWarnings)
include(Sanitizers)
include(Dependencies)
include(InstallRules)

kshar_find_python_and_nanobind()

add_subdirectory(core)

function(kshar_add_populated_subdir rel_dir)
  set(_cmake_file "${CMAKE_CURRENT_SOURCE_DIR}/${rel_dir}/CMakeLists.txt")
  if(EXISTS "${_cmake_file}")
    file(SIZE "${_cmake_file}" _cmake_sz)
    if(_cmake_sz GREATER 0)
      add_subdirectory("${rel_dir}")
    endif()
  endif()
endfunction()

if(KSHAR_BUILD_CLI)
  kshar_add_populated_subdir(apps)
endif()

if(KSHAR_BUILD_TESTS OR KSHAR_ENABLE_FUZZING)
  enable_testing()
  kshar_add_populated_subdir(tests)
endif()

if(KSHAR_BUILD_EXAMPLES)
  kshar_add_populated_subdir(examples/01_cpp_embed)
  kshar_add_populated_subdir(examples/02_c_ffi_minimal)
endif()

kshar_configure_install_rules()
