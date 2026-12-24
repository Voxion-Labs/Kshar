set(_kshar_fuzz_targets
  fuzz_trace_reader
  fuzz_plugin_validator
)

foreach(_fuzz_name IN LISTS _kshar_fuzz_targets)
  set(_fuzz_src "${CMAKE_CURRENT_SOURCE_DIR}/${_fuzz_name}.cpp")
  if(EXISTS "${_fuzz_src}")
    file(SIZE "${_fuzz_src}" _fuzz_sz)
    if(_fuzz_sz GREATER 0)
      add_executable(${_fuzz_name} "${_fuzz_src}")
      target_link_libraries(${_fuzz_name} PRIVATE Kshar::kshar_core)
      set_target_properties(${_fuzz_name} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
      )
      kshar_apply_strict_fp(${_fuzz_name})
      kshar_apply_warnings(${_fuzz_name})
      kshar_apply_sanitizers(${_fuzz_name})
      target_link_options(${_fuzz_name} PRIVATE -fsanitize=fuzzer)
    endif()
  endif()
endforeach()
