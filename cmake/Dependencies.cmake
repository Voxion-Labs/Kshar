# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

include_guard(GLOBAL)

find_package(Threads REQUIRED)

# Optional Python + nanobind discovery when building the zero-copy extension module.
function(kshar_find_python_and_nanobind)
  if(NOT KSHAR_BUILD_PYTHON)
    return()
  endif()

  find_package(Python 3.11 COMPONENTS Interpreter Development.Module REQUIRED)

  find_package(nanobind CONFIG QUIET)
  if(NOT nanobind_FOUND)
    execute_process(
      COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
      OUTPUT_VARIABLE _kshar_nb_dir
      OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE _kshar_nb_rc
      ERROR_QUIET
    )
    if(_kshar_nb_rc EQUAL 0 AND EXISTS "${_kshar_nb_dir}")
      list(APPEND CMAKE_PREFIX_PATH "${_kshar_nb_dir}")
      find_package(nanobind CONFIG REQUIRED)
    else()
      message(FATAL_ERROR
        "nanobind CMake package not found for Python (${Python_EXECUTABLE}). "
        "Install nanobind or disable KSHAR_BUILD_PYTHON."
      )
    endif()
  endif()
endfunction()
