add_executable(bench_ringbuffer_latency "${CMAKE_CURRENT_SOURCE_DIR}/bench_ringbuffer_latency.cpp")
target_link_libraries(bench_ringbuffer_latency PRIVATE Kshar::kshar_core)
set_target_properties(bench_ringbuffer_latency PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)
kshar_apply_strict_fp(bench_ringbuffer_latency)
kshar_apply_warnings(bench_ringbuffer_latency)
kshar_apply_sanitizers(bench_ringbuffer_latency)

kshar_add_populated_subdir(cpp)
