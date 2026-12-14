# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

set(_kshar_gen_tests_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${_kshar_gen_tests_dir}")

set(_kshar_smoke_test_cpp "${_kshar_gen_tests_dir}/test_core_types_smoke.cpp")
file(WRITE "${_kshar_smoke_test_cpp}"
"// Auto-generated core types and build metadata smoke test.\n"
"#include \"kshar/types.hpp\"\n"
"#include \"kshar/version.hpp\"\n"
"\n"
"#include <cstdio>\n"
"#include <string_view>\n"
"\n"
"#define KSHAR_CHECK(cond)                                                     \\\n"
"    do {                                                                      \\\n"
"        if (!(cond)) {                                                        \\\n"
"            std::fprintf(stderr, \"FAIL: %s (%s:%d)\\n\", #cond, __FILE__,      \\\n"
"                         __LINE__);                                           \\\n"
"            return 1;                                                         \\\n"
"        }                                                                     \\\n"
"    } while (false)\n"
"\n"
"int main() {\n"
"    const std::string_view ver = kshar::core_build_version();\n"
"    KSHAR_CHECK(ver == kshar::kVersionString);\n"
"    KSHAR_CHECK(kshar::dtype_size_bytes(kshar::DType::Float64) == 8U);\n"
"    KSHAR_CHECK(kshar::dtype_size_bytes(kshar::DType::Float32) == 4U);\n"
"    KSHAR_CHECK(kshar::dtype_size_bytes(kshar::DType::Float16) == 2U);\n"
"    KSHAR_CHECK(kshar::dtype_size_bytes(kshar::DType::BFloat16) == 2U);\n"
"    KSHAR_CHECK(kshar::dtype_size_bytes(kshar::DType::Float8E4M3) == 1U);\n"
"    KSHAR_CHECK(kshar::dtype_is_floating(kshar::DType::Float8E5M2));\n"
"    KSHAR_CHECK(!kshar::dtype_is_floating(kshar::DType::Int8));\n"
"    KSHAR_CHECK(std::string_view(kshar::status_message(kshar::StatusCode::Ok)) == \"ok\");\n"
"\n"
"    float buf[6]{};\n"
"    kshar::TensorView tv{};\n"
"    tv.data = buf;\n"
"    tv.dtype = kshar::DType::Float32;\n"
"    tv.ndim = 2;\n"
"    tv.writable = true;\n"
"    tv.shape = {2, 3, 0, 0, 0, 0, 0, 0};\n"
"    tv.byte_strides = {12, 4, 0, 0, 0, 0, 0, 0};\n"
"    KSHAR_CHECK(tv.is_valid());\n"
"    KSHAR_CHECK(tv.numel() == 6);\n"
"    KSHAR_CHECK(tv.is_c_contiguous());\n"
"\n"
"    tv.byte_strides = {-12, -4, 0, 0, 0, 0, 0, 0};\n"
"    KSHAR_CHECK(!tv.is_c_contiguous());\n"
"    return 0;\n"
"}\n"
)

add_executable(kshar_test_core_types "${_kshar_smoke_test_cpp}")
target_link_libraries(kshar_test_core_types PRIVATE Kshar::kshar_core)
set_target_properties(kshar_test_core_types PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)
kshar_apply_strict_fp(kshar_test_core_types)
kshar_apply_warnings(kshar_test_core_types)
kshar_apply_sanitizers(kshar_test_core_types)
add_test(NAME kshar.cpp.core_types_smoke COMMAND kshar_test_core_types)

set(_kshar_cpp_tests
  test_hal_topology
  test_prng_determinism
  test_watchdog_abort
  test_ieee754_injector
  test_synthetic_anomalies
  test_ring_buffer
  test_trace_roundtrip
  test_plugin_loader
)

foreach(_test_name IN LISTS _kshar_cpp_tests)
  set(_test_src "${CMAKE_CURRENT_SOURCE_DIR}/${_test_name}.cpp")
  if(EXISTS "${_test_src}")
    file(SIZE "${_test_src}" _test_sz)
    if(_test_sz GREATER 0)
      set(_target_name "kshar_${_test_name}")
      add_executable(${_target_name} "${_test_src}")
      target_link_libraries(${_target_name} PRIVATE Kshar::kshar_core)
      set_target_properties(${_target_name} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
      )
      kshar_apply_strict_fp(${_target_name})
      kshar_apply_warnings(${_target_name})
      kshar_apply_sanitizers(${_target_name})
      add_test(NAME "kshar.cpp.${_test_name}" COMMAND ${_target_name})
    endif()
  endif()
endforeach()
