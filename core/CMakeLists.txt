# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

set(_kshar_generated_inc "${PROJECT_BINARY_DIR}/generated/include")
file(MAKE_DIRECTORY "${_kshar_generated_inc}/kshar")

configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/include/kshar/version.hpp.in"
  "${_kshar_generated_inc}/kshar/version.hpp"
  @ONLY
)

set(_kshar_generated_src "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${_kshar_generated_src}")
set(_kshar_build_info_cpp "${_kshar_generated_src}/kshar_build_info.cpp")
file(WRITE "${_kshar_build_info_cpp}"
"// Auto-generated build metadata translation unit.\n"
"#include \"kshar/types.hpp\"\n"
"#include \"kshar/version.hpp\"\n"
"\n"
"namespace kshar {\n"
"const char* core_build_version() noexcept {\n"
"    return KSHAR_VERSION_STRING;\n"
"}\n"
"} // namespace kshar\n"
)

set(_kshar_candidate_sources
  src/hal/timer.cpp
  src/hal/topology.cpp
  src/hal/memory_guard.cpp
  src/hal/sensors.cpp
  src/engine/prng.cpp
  src/engine/watchdog.cpp
  src/engine/sandbox.cpp
  src/engine/scheduler.cpp
  src/engine/runtime.cpp
  src/fault/ieee754_injector.cpp
  src/fault/tensor_mutator.cpp
  src/fault/stuck_bit_model.cpp
  src/fault/burst_fault_model.cpp
  src/fault/precision_decay.cpp
  src/fault/synthetic_anomalies.cpp
  src/stress/false_sharing.cpp
  src/stress/lock_contention.cpp
  src/stress/cache_ladder.cpp
  src/stress/branch_misprediction.cpp
  src/stress/simd_throughput.cpp
  src/stress/tlb_pressure.cpp
  src/stress/memory_bandwidth.cpp
  src/telemetry/ring_buffer.cpp
  src/telemetry/hdr_histogram.cpp
  src/telemetry/trace_writer.cpp
  src/telemetry/trace_reader.cpp
  src/api/c_api.cpp
  src/api/ipc_stream.cpp
  src/plugins/validator.cpp
  src/plugins/registry.cpp
)

if(KSHAR_OS_LINUX)
  list(APPEND _kshar_candidate_sources src/hal/affinity_linux.cpp src/plugins/loader_posix.cpp)
elseif(KSHAR_OS_WINDOWS)
  list(APPEND _kshar_candidate_sources src/hal/affinity_windows.cpp src/plugins/loader_win32.cpp)
elseif(KSHAR_OS_MACOS)
  list(APPEND _kshar_candidate_sources src/hal/affinity_macos.cpp src/plugins/loader_posix.cpp)
endif()

set(_kshar_active_sources "${_kshar_build_info_cpp}")
foreach(_rel_src IN LISTS _kshar_candidate_sources)
  set(_abs_src "${CMAKE_CURRENT_SOURCE_DIR}/${_rel_src}")
  if(EXISTS "${_abs_src}")
    file(SIZE "${_abs_src}" _src_size)
    if(_src_size GREATER 0)
      list(APPEND _kshar_active_sources "${_abs_src}")
    endif()
  endif()
endforeach()

if(KSHAR_BUILD_SHARED)
  add_library(kshar_core SHARED ${_kshar_active_sources})
  target_compile_definitions(kshar_core PRIVATE KSHAR_EXPORTS)
else()
  add_library(kshar_core STATIC ${_kshar_active_sources})
  target_compile_definitions(kshar_core PUBLIC KSHAR_STATIC_DEFINE)
endif()

add_library(Kshar::kshar_core ALIAS kshar_core)

set_target_properties(kshar_core PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
  EXPORT_NAME kshar_core
)

target_include_directories(kshar_core
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${_kshar_generated_inc}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

kshar_apply_platform_definitions(kshar_core)
kshar_apply_strict_fp(kshar_core)
kshar_apply_warnings(kshar_core)
kshar_apply_sanitizers(kshar_core)
kshar_enable_lto(kshar_core)

target_link_libraries(kshar_core PUBLIC Threads::Threads)

if(KSHAR_OS_LINUX)
  target_link_libraries(kshar_core PRIVATE ${CMAKE_DL_LIBS})
elseif(KSHAR_OS_WINDOWS)
  target_link_libraries(kshar_core PRIVATE psapi)
endif()

if(KSHAR_BUILD_PYTHON)
  add_subdirectory(bindings)
endif()
