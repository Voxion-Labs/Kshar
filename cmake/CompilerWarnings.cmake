# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

include_guard(GLOBAL)

function(kshar_apply_warnings target_name)
  set(_msvc_warnings
    /W4
    /permissive-
    /utf-8
    /Zc:__cplusplus
    /Zc:preprocessor
    /EHsc
    /wd4127  # conditional expression is constant in templates
    /wd4324  # structure padded due to explicit alignas(64) cache-line alignment
  )

  set(_gcc_clang_warnings
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wunused
    -Wformat=2
    -Wimplicit-fallthrough
    -Wconversion
    -Wsign-conversion
    -Wnull-dereference
  )

  set(_cxx_only_gcc_clang_warnings
    -Wnon-virtual-dtor
    -Wold-style-cast
    -Woverloaded-virtual
  )

  if(KSHAR_COMPILER_MSVC OR KSHAR_COMPILER_CLANG_CL)
    target_compile_options(${target_name} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:${_msvc_warnings}>)
    if(KSHAR_WERROR)
      target_compile_options(${target_name} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/WX>)
    endif()
  elseif(KSHAR_COMPILER_CLANG OR KSHAR_COMPILER_GCC)
    target_compile_options(${target_name} PRIVATE
      $<$<COMPILE_LANGUAGE:C,CXX>:${_gcc_clang_warnings}>
      $<$<COMPILE_LANGUAGE:CXX>:${_cxx_only_gcc_clang_warnings}>
    )
    if(KSHAR_WERROR)
      target_compile_options(${target_name} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-Werror>)
    endif()
  endif()
endfunction()
