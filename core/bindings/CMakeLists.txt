# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

set(_kshar_bind_sources "${CMAKE_CURRENT_SOURCE_DIR}/module.cpp")
set(_kshar_bind_defs "")

set(_kshar_optional_bindings
  "bind_hal.cpp:KSHAR_HAS_BIND_HAL=1"
  "bind_fault.cpp:KSHAR_HAS_BIND_FAULT=1"
  "bind_stress.cpp:KSHAR_HAS_BIND_STRESS=1"
  "bind_telemetry.cpp:KSHAR_HAS_BIND_TELEMETRY=1"
  "bind_plugins.cpp:KSHAR_HAS_BIND_PLUGINS=1"
)

foreach(_entry IN LISTS _kshar_optional_bindings)
  string(REPLACE ":" ";" _parts "${_entry}")
  list(GET _parts 0 _rel_file)
  list(GET _parts 1 _def_macro)
  set(_abs_file "${CMAKE_CURRENT_SOURCE_DIR}/${_rel_file}")
  if(EXISTS "${_abs_file}")
    file(SIZE "${_abs_file}" _file_sz)
    if(_file_sz GREATER 0)
      list(APPEND _kshar_bind_sources "${_abs_file}")
      list(APPEND _kshar_bind_defs "${_def_macro}")
    endif()
  endif()
endforeach()

nanobind_add_module(_core NB_STATIC ${_kshar_bind_sources})

target_link_libraries(_core PRIVATE Kshar::kshar_core)
if(_kshar_bind_defs)
  target_compile_definitions(_core PRIVATE ${_kshar_bind_defs})
endif()

set_target_properties(_core PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)

kshar_apply_platform_definitions(_core)
kshar_apply_strict_fp(_core)
kshar_apply_warnings(_core)
# CPython macros (_Py_CAST, Py_SIZE) and nanobind inline headers trigger -Wold-style-cast / -Wshadow.
if(KSHAR_COMPILER_CLANG OR KSHAR_COMPILER_GCC)
  target_compile_options(_core PRIVATE -Wno-old-style-cast -Wno-shadow)
endif()
kshar_apply_sanitizers(_core)

if(SKBUILD)
  install(TARGETS _core LIBRARY DESTINATION kshar)
endif()
