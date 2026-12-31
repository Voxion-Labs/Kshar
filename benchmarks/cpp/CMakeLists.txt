set(_kshar_cpp_benchmarks
  bench_fault_throughput
  bench_contention_scaling
  bench_roofline_suite
  bench_hdr_jitter
)

foreach(_bench_name IN LISTS _kshar_cpp_benchmarks)
  set(_bench_src "${CMAKE_CURRENT_SOURCE_DIR}/${_bench_name}.cpp")
  if(EXISTS "${_bench_src}")
    file(SIZE "${_bench_src}" _bench_sz)
    if(_bench_sz GREATER 0)
      set(_target_name "kshar_${_bench_name}")
      add_executable(${_target_name} "${_bench_src}")
      target_link_libraries(${_target_name} PRIVATE Kshar::kshar_core)
      target_include_directories(${_target_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
      set_target_properties(${_target_name} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
      )
      kshar_apply_strict_fp(${_target_name})
      kshar_apply_warnings(${_target_name})
      kshar_apply_sanitizers(${_target_name})
    endif()
  endif()
endforeach()
