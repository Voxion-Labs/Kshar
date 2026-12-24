# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

cmake_minimum_required(VERSION 3.24)
project(kshar_cache_contention_sample VERSION 1.0.0 LANGUAGES CXX)

find_package(Threads REQUIRED)

if(NOT TARGET Kshar::kshar_core)
  if(DEFINED KSHAR_CORE_INCLUDE_DIR)
    set(_kshar_inc "${KSHAR_CORE_INCLUDE_DIR}")
  elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../core/include/kshar/plugin_abi.hpp")
    set(_kshar_inc "${CMAKE_CURRENT_SOURCE_DIR}/../../../core/include")
  else()
    find_package(Kshar CONFIG REQUIRED)
  endif()
endif()

add_library(cache_contention_sample MODULE plugin.cpp)
set_target_properties(cache_contention_sample PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
  PREFIX ""
)

target_compile_definitions(cache_contention_sample PRIVATE KSHAR_STATIC_DEFINE)
target_link_libraries(cache_contention_sample PRIVATE Threads::Threads)

if(TARGET Kshar::kshar_core)
  target_include_directories(cache_contention_sample PRIVATE
    $<TARGET_PROPERTY:Kshar::kshar_core,INTERFACE_INCLUDE_DIRECTORIES>
  )
elseif(DEFINED _kshar_inc)
  target_include_directories(cache_contention_sample PRIVATE "${_kshar_inc}")
else()
  target_link_libraries(cache_contention_sample PRIVATE Kshar::kshar_core)
endif()

if(MSVC)
  target_compile_options(cache_contention_sample PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(cache_contention_sample PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Werror)
endif()
