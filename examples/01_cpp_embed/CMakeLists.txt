# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

cmake_minimum_required(VERSION 3.24)
project(kshar_example_cpp_embed LANGUAGES CXX)

if(NOT TARGET Kshar::kshar_core)
  find_package(Kshar CONFIG REQUIRED)
endif()

add_executable(kshar_example_01_cpp_embed main.cpp)
target_link_libraries(kshar_example_01_cpp_embed PRIVATE Kshar::kshar_core)
set_target_properties(kshar_example_01_cpp_embed PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)

if(COMMAND kshar_apply_platform_definitions)
  kshar_apply_platform_definitions(kshar_example_01_cpp_embed)
  kshar_apply_strict_fp(kshar_example_01_cpp_embed)
  kshar_apply_warnings(kshar_example_01_cpp_embed)
  kshar_apply_sanitizers(kshar_example_01_cpp_embed)
endif()
