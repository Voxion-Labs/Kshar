# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

include_guard(GLOBAL)

set(KSHAR_OS_LINUX FALSE)
set(KSHAR_OS_WINDOWS FALSE)
set(KSHAR_OS_MACOS FALSE)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(KSHAR_OS_LINUX TRUE)
  set(KSHAR_PLATFORM_NAME "linux")
elseif(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set(KSHAR_OS_WINDOWS TRUE)
  set(KSHAR_PLATFORM_NAME "windows")
elseif(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(KSHAR_OS_MACOS TRUE)
  set(KSHAR_PLATFORM_NAME "macos")
else()
  message(FATAL_ERROR "Unsupported operating system: ${CMAKE_SYSTEM_NAME}")
endif()

set(KSHAR_ARCH_X86_64 FALSE)
set(KSHAR_ARCH_ARM64 FALSE)

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _kshar_proc_lower)
if(_kshar_proc_lower MATCHES "^(x86_64|amd64|x64)$")
  set(KSHAR_ARCH_X86_64 TRUE)
  set(KSHAR_ARCH_NAME "x86_64")
elseif(_kshar_proc_lower MATCHES "^(arm64|aarch64)$")
  set(KSHAR_ARCH_ARM64 TRUE)
  set(KSHAR_ARCH_NAME "arm64")
else()
  set(KSHAR_ARCH_NAME "${CMAKE_SYSTEM_PROCESSOR}")
endif()

set(KSHAR_COMPILER_MSVC FALSE)
set(KSHAR_COMPILER_CLANG_CL FALSE)
set(KSHAR_COMPILER_CLANG FALSE)
set(KSHAR_COMPILER_GCC FALSE)

if(MSVC)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(KSHAR_COMPILER_CLANG_CL TRUE)
  else()
    set(KSHAR_COMPILER_MSVC TRUE)
  endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set(KSHAR_COMPILER_CLANG TRUE)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set(KSHAR_COMPILER_GCC TRUE)
endif()

function(kshar_apply_platform_definitions target_name)
  if(KSHAR_OS_LINUX)
    target_compile_definitions(${target_name} PUBLIC KSHAR_PLATFORM_LINUX=1)
  elseif(KSHAR_OS_WINDOWS)
    target_compile_definitions(${target_name}
      PUBLIC KSHAR_PLATFORM_WINDOWS=1
      PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    )
  elseif(KSHAR_OS_MACOS)
    target_compile_definitions(${target_name} PUBLIC KSHAR_PLATFORM_MACOS=1)
  endif()

  if(KSHAR_ARCH_X86_64)
    target_compile_definitions(${target_name} PUBLIC KSHAR_ARCH_X86_64=1)
  elseif(KSHAR_ARCH_ARM64)
    target_compile_definitions(${target_name} PUBLIC KSHAR_ARCH_ARM64=1)
  endif()
endfunction()

# Enforce deterministic IEEE-754 floating-point semantics (no fast-math or FMA contraction).
function(kshar_apply_strict_fp target_name)
  if(KSHAR_COMPILER_MSVC OR KSHAR_COMPILER_CLANG_CL)
    target_compile_options(${target_name} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>)
  elseif(KSHAR_COMPILER_CLANG OR KSHAR_COMPILER_GCC)
    target_compile_options(${target_name} PRIVATE
      $<$<COMPILE_LANGUAGE:C,CXX>:-fno-fast-math -ffp-contract=off>
    )
  endif()
endfunction()
