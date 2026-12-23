/* Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved. */
/* Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE. */

#ifndef KSHAR_C_API_H
#define KSHAR_C_API_H

/* NOLINTBEGIN(modernize-deprecated-headers,modernize-use-using,modernize-redundant-void-arg) */

#include "kshar/export.h"

#include <stddef.h>
#include <stdint.h>

#define KSHAR_C_API_VERSION 1U
#define KSHAR_C_MAX_TENSOR_DIMS 8U

KSHAR_C_EXTERN_BEGIN

typedef enum kshar_status_e {
    KSHAR_STATUS_OK = 0,
    KSHAR_STATUS_INVALID_ARGUMENT = 1,
    KSHAR_STATUS_OUT_OF_BOUNDS = 2,
    KSHAR_STATUS_READ_ONLY_BUFFER = 3,
    KSHAR_STATUS_UNSUPPORTED_DTYPE = 4,
    KSHAR_STATUS_INVALID_STRIDE = 5,
    KSHAR_STATUS_ALIGNMENT_ERROR = 6,
    KSHAR_STATUS_TIMEOUT = 7,
    KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED = 8,
    KSHAR_STATUS_THERMAL_ABORT = 9,
    KSHAR_STATUS_SANDBOX_FAULT = 10,
    KSHAR_STATUS_PLUGIN_ABI_MISMATCH = 11,
    KSHAR_STATUS_PLUGIN_LOAD_FAILED = 12,
    KSHAR_STATUS_CORRUPT_TRACE = 13,
    KSHAR_STATUS_IO_ERROR = 14,
    KSHAR_STATUS_NOT_SUPPORTED = 15,
    KSHAR_STATUS_INTERNAL_ERROR = 16
} kshar_status_t;

typedef enum kshar_dtype_e {
    KSHAR_DTYPE_FLOAT64 = 0,
    KSHAR_DTYPE_FLOAT32 = 1,
    KSHAR_DTYPE_FLOAT16 = 2,
    KSHAR_DTYPE_BFLOAT16 = 3,
    KSHAR_DTYPE_FLOAT8_E4M3 = 4,
    KSHAR_DTYPE_FLOAT8_E5M2 = 5,
    KSHAR_DTYPE_INT32 = 6,
    KSHAR_DTYPE_INT16 = 7,
    KSHAR_DTYPE_INT8 = 8,
    KSHAR_DTYPE_UINT8 = 9
} kshar_dtype_t;

typedef enum kshar_bit_region_e {
    KSHAR_REGION_ANY = 0,
    KSHAR_REGION_SIGN = 1,
    KSHAR_REGION_EXPONENT = 2,
    KSHAR_REGION_MANTISSA = 3,
    KSHAR_REGION_EXPONENT_MSB = 4,
    KSHAR_REGION_MANTISSA_MSB = 5,
    KSHAR_REGION_EXPLICIT_BIT = 6
} kshar_bit_region_t;

typedef enum kshar_fault_kind_e {
    KSHAR_FAULT_BIT_FLIP = 0,
    KSHAR_FAULT_STUCK_AT_ZERO = 1,
    KSHAR_FAULT_STUCK_AT_ONE = 2,
    KSHAR_FAULT_BURST = 3,
    KSHAR_FAULT_PRECISION_DECAY = 4,
    KSHAR_FAULT_NAN_CASCADE = 5,
    KSHAR_FAULT_SUBNORMAL_STORM = 6,
    KSHAR_FAULT_BIT_ROT = 7,
    KSHAR_FAULT_REDUCTION_SCRAMBLE = 8
} kshar_fault_kind_t;

typedef enum kshar_rounding_mode_e {
    KSHAR_ROUND_NEAREST_EVEN = 0,
    KSHAR_ROUND_TRUNCATE_ZERO = 1,
    KSHAR_ROUND_STOCHASTIC = 2
} kshar_rounding_mode_t;

typedef enum kshar_stress_kind_e {
    KSHAR_STRESS_FALSE_SHARING = 0,
    KSHAR_STRESS_LOCK_CONTENTION = 1,
    KSHAR_STRESS_CACHE_LADDER = 2,
    KSHAR_STRESS_BRANCH_MISPREDICTION = 3,
    KSHAR_STRESS_SIMD_THROUGHPUT = 4,
    KSHAR_STRESS_TLB_PRESSURE = 5,
    KSHAR_STRESS_MEMORY_BANDWIDTH = 6
} kshar_stress_kind_t;

typedef enum kshar_contention_primitive_e {
    KSHAR_PRIMITIVE_STD_MUTEX = 0,
    KSHAR_PRIMITIVE_SPIN_LOCK_TTAS = 1,
    KSHAR_PRIMITIVE_ATOMIC_CAS = 2
} kshar_contention_primitive_t;

typedef struct kshar_seed_key_s {
    uint64_t campaign_seed;
    uint64_t run_id;
    uint32_t worker_id;
    uint32_t op_id;
} kshar_seed_key_t;

typedef struct kshar_tensor_view_s {
    void* data;
    int64_t shape[KSHAR_C_MAX_TENSOR_DIMS];
    int64_t byte_strides[KSHAR_C_MAX_TENSOR_DIMS];
    uint8_t dtype;
    uint8_t ndim;
    uint8_t writable;
    uint8_t reserved[5];
} kshar_tensor_view_t;

typedef struct kshar_fault_campaign_spec_s {
    uint32_t struct_size;
    uint8_t fault_kind;
    uint8_t bit_region;
    uint8_t explicit_bit_index;
    uint8_t bits_per_element;
    double injection_rate;
    uint64_t target_count;
    uint8_t stuck_to_one;
    uint8_t simulated_dtype;
    uint8_t rounding_mode;
    uint8_t flush_subnormals_to_zero;
    uint8_t random_burst_mask;
    uint8_t quiet_nan;
    uint16_t reserved;
    double spatial_clustering;
    uint32_t burst_bit_width;
    uint32_t adjacent_elements;
    uint32_t tile_size;
    uint32_t reserved2;
    double drift_scale;
    double intensity;
} kshar_fault_campaign_spec_t;

typedef struct kshar_fault_report_s {
    int32_t status;
    uint32_t reserved;
    uint64_t total_elements;
    uint64_t elements_mutated;
    uint64_t bits_flipped;
    uint64_t nan_inf_induced;
    uint64_t subnormals_induced;
    uint64_t elapsed_ns;
} kshar_fault_report_t;

typedef struct kshar_stress_spec_s {
    uint32_t struct_size;
    uint8_t stress_kind;
    uint8_t pin_threads;
    uint8_t padded_baseline;
    uint8_t force_scalar;
    uint32_t threads;
    uint32_t primitive_or_pattern;
    uint64_t duration_ms;
    uint64_t max_iterations;
    uint64_t seed;
    uint64_t working_set_or_span_bytes;
    uint32_t stride_bytes;
    uint32_t param_a;
    uint32_t param_b;
    uint32_t reserved;
    double prob_param;
} kshar_stress_spec_t;

typedef struct kshar_stress_result_s {
    int32_t status;
    uint8_t kind;
    uint8_t aborted_by_watchdog;
    uint16_t reserved;
    uint32_t threads_used;
    uint32_t reserved2;
    uint64_t total_ops;
    uint64_t bytes_touched;
    uint64_t elapsed_ns;
    uint64_t checksum;
    double ops_per_sec;
    double ns_per_op;
    double bandwidth_gbps;
} kshar_stress_result_t;

typedef struct kshar_topology_s {
    uint32_t logical_cores;
    uint32_t physical_cores;
    uint32_t numa_nodes;
    uint32_t page_size_bytes;
    uint32_t cache_line_bytes;
    uint8_t has_avx2;
    uint8_t has_neon;
    uint16_t reserved;
    uint64_t total_ram_bytes;
    uint64_t l1d_bytes;
    uint64_t l2_bytes;
    uint64_t l3_bytes;
    char arch_name[32];
    char os_name[32];
} kshar_topology_t;

typedef struct kshar_hdr_summary_s {
    uint64_t total_count;
    uint64_t min_value;
    uint64_t max_value;
    double mean;
    double stddev;
    double p50;
    double p95;
    double p99;
    double p99_9;
    double p99_99;
} kshar_hdr_summary_t;

typedef struct kshar_rng_s kshar_rng_t;
typedef struct kshar_watchdog_s kshar_watchdog_t;
typedef struct kshar_hdr_s kshar_hdr_t;
typedef struct kshar_trace_writer_s kshar_trace_writer_t;

KSHAR_API uint32_t kshar_c_api_version(void);
KSHAR_API const char* kshar_version_string(void);
KSHAR_API const char* kshar_status_message(int32_t status_code);
KSHAR_API uint64_t kshar_monotonic_ns(void);
KSHAR_API int32_t kshar_probe_topology(kshar_topology_t* out_topo);

KSHAR_API kshar_rng_t* kshar_rng_create(uint64_t seed);
KSHAR_API kshar_rng_t* kshar_rng_create_keyed(const kshar_seed_key_t* key);
KSHAR_API void kshar_rng_destroy(kshar_rng_t* rng);
KSHAR_API uint64_t kshar_rng_next_u64(kshar_rng_t* rng);
KSHAR_API double kshar_rng_next_unit_f64(kshar_rng_t* rng);

KSHAR_API kshar_watchdog_t* kshar_watchdog_create(uint64_t wall_timeout_ms, uint64_t max_rss_bytes,
                                                  double max_temp_celsius,
                                                  uint32_t poll_interval_ms);
KSHAR_API void kshar_watchdog_destroy(kshar_watchdog_t* wd);
KSHAR_API int32_t kshar_watchdog_start(kshar_watchdog_t* wd);
KSHAR_API void kshar_watchdog_stop(kshar_watchdog_t* wd);
KSHAR_API uint8_t kshar_watchdog_should_abort(const kshar_watchdog_t* wd);
KSHAR_API int32_t kshar_watchdog_abort_reason(const kshar_watchdog_t* wd);

KSHAR_API void kshar_fault_spec_init(kshar_fault_campaign_spec_t* spec);
KSHAR_API int32_t kshar_execute_fault_campaign(const kshar_tensor_view_t* view,
                                               const kshar_fault_campaign_spec_t* spec,
                                               kshar_rng_t* rng,
                                               kshar_fault_report_t* out_report);

KSHAR_API void kshar_stress_spec_init(kshar_stress_spec_t* spec, uint8_t stress_kind);
KSHAR_API int32_t kshar_run_stress(const kshar_stress_spec_t* spec,
                                   kshar_stress_result_t* out_result, kshar_watchdog_t* wd);

KSHAR_API uint32_t kshar_crc32c(const void* data, size_t len);

KSHAR_API kshar_hdr_t* kshar_hdr_create(uint64_t lowest_discernible, uint64_t highest_trackable,
                                        uint8_t significant_digits);
KSHAR_API void kshar_hdr_destroy(kshar_hdr_t* hdr);
KSHAR_API uint8_t kshar_hdr_record(kshar_hdr_t* hdr, uint64_t value, uint64_t count);
KSHAR_API int32_t kshar_hdr_summarize(const kshar_hdr_t* hdr, kshar_hdr_summary_t* out_summary);

KSHAR_API kshar_trace_writer_t* kshar_trace_writer_create(size_t flush_threshold_events);
KSHAR_API void kshar_trace_writer_destroy(kshar_trace_writer_t* writer);
KSHAR_API int32_t kshar_trace_writer_open(kshar_trace_writer_t* writer, const char* path,
                                          uint64_t campaign_seed, uint64_t run_id);
KSHAR_API int32_t kshar_trace_writer_write_hdr_summary(kshar_trace_writer_t* writer,
                                                       const kshar_hdr_summary_t* summary);
KSHAR_API int32_t kshar_trace_writer_write_metadata(kshar_trace_writer_t* writer,
                                                    const char* utf8_metadata);
KSHAR_API int32_t kshar_trace_writer_close(kshar_trace_writer_t* writer);

KSHAR_C_EXTERN_END

/* NOLINTEND(modernize-deprecated-headers,modernize-use-using,modernize-redundant-void-arg) */

#endif /* KSHAR_C_API_H */
