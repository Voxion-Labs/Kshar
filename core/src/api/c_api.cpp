// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"
#include "kshar/kshar_c_api.h"
#include "kshar/stress.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"
#include "kshar/watchdog.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

struct kshar_rng_s {
    explicit kshar_rng_s(std::uint64_t seed) noexcept : impl(seed) {}
    explicit kshar_rng_s(const kshar::SeedKey& key) noexcept : impl(key) {}
    kshar::DeterministicRng impl;
};

struct kshar_watchdog_s {
    explicit kshar_watchdog_s(const kshar::engine::WatchdogPolicy& policy) noexcept
        : impl(policy) {}
    kshar::engine::Watchdog impl;
};

struct kshar_hdr_s {
    explicit kshar_hdr_s(const kshar::telemetry::HdrHistogramConfig& cfg) noexcept : impl(cfg) {}
    kshar::telemetry::HdrHistogram impl;
};

struct kshar_trace_writer_s {
    explicit kshar_trace_writer_s(std::size_t flush_threshold) noexcept : impl(flush_threshold) {}
    kshar::telemetry::TraceWriter impl;
};

namespace {

[[nodiscard]] std::int32_t to_c_status(kshar::StatusCode rc) noexcept {
    return static_cast<std::int32_t>(rc);
}

void copy_fixed_str(char* dst, std::size_t dst_cap, const std::string& src) noexcept {
    if (dst == nullptr || dst_cap == 0U) {
        return;
    }
    const std::size_t n = std::min<std::size_t>(src.size(), dst_cap - 1U);
    if (n > 0U) {
        std::copy_n(src.data(), n, dst);
    }
    std::fill_n(dst + n, dst_cap - n, '\0');
}

[[nodiscard]] bool valid_dtype(std::uint8_t raw) noexcept {
    return raw <= static_cast<std::uint8_t>(kshar::DType::UInt8);
}

[[nodiscard]] bool valid_bit_region(std::uint8_t raw) noexcept {
    return raw <= static_cast<std::uint8_t>(kshar::fault::BitRegion::ExplicitBit);
}

[[nodiscard]] bool valid_fault_kind(std::uint8_t raw) noexcept {
    return raw <= static_cast<std::uint8_t>(kshar::fault::FaultKind::ReductionScramble);
}

[[nodiscard]] bool valid_rounding_mode(std::uint8_t raw) noexcept {
    return raw <= static_cast<std::uint8_t>(kshar::fault::RoundingMode::Stochastic);
}

[[nodiscard]] bool valid_stress_kind(std::uint8_t raw) noexcept {
    return raw <= static_cast<std::uint8_t>(kshar::stress::StressKind::MemoryBandwidth);
}

[[nodiscard]] kshar::stress::StressCommonConfig
extract_common_stress(const kshar_stress_spec_t& spec) noexcept {
    return kshar::stress::StressCommonConfig{
        .threads = spec.threads,
        .duration_ms = spec.duration_ms,
        .max_iterations = spec.max_iterations,
        .pin_threads = (spec.pin_threads != 0U),
        .seed = spec.seed,
    };
}

} // namespace

uint32_t kshar_c_api_version() {
    return KSHAR_C_API_VERSION;
}

const char* kshar_version_string() {
    return kshar::core_build_version();
}

const char* kshar_status_message(int32_t status_code) {
    if (status_code < 0 ||
        status_code > static_cast<std::int32_t>(kshar::StatusCode::InternalError)) {
        return "unknown status";
    }
    return kshar::status_message(static_cast<kshar::StatusCode>(status_code));
}

uint64_t kshar_monotonic_ns() {
    return kshar::hal::monotonic_ns();
}

int32_t kshar_probe_topology(kshar_topology_t* out_topo) {
    if (out_topo == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }

    try {
        const kshar::hal::TopologyInfo info = kshar::hal::probe_topology();
        std::memset(out_topo, 0, sizeof(*out_topo));
        out_topo->logical_cores = info.logical_cores;
        out_topo->physical_cores = info.physical_cores;
        out_topo->numa_nodes = info.numa_nodes;
        out_topo->page_size_bytes = info.page_size_bytes;
        out_topo->cache_line_bytes = info.cache_line_bytes;
        out_topo->has_avx2 = info.has_avx2 ? 1U : 0U;
        out_topo->has_neon = info.has_neon ? 1U : 0U;
        out_topo->total_ram_bytes = info.total_ram_bytes;
        out_topo->l1d_bytes = info.l1d_bytes;
        out_topo->l2_bytes = info.l2_bytes;
        out_topo->l3_bytes = info.l3_bytes;
        copy_fixed_str(out_topo->arch_name, sizeof(out_topo->arch_name), info.arch_name);
        copy_fixed_str(out_topo->os_name, sizeof(out_topo->os_name), info.os_name);
        return KSHAR_STATUS_OK;
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

kshar_rng_t* kshar_rng_create(uint64_t seed) {
    return new (std::nothrow) kshar_rng_s(seed);
}

kshar_rng_t* kshar_rng_create_keyed(const kshar_seed_key_t* key) {
    if (key == nullptr) {
        return nullptr;
    }
    const kshar::SeedKey seed_key{
        .campaign_seed = key->campaign_seed,
        .run_id = key->run_id,
        .worker_id = key->worker_id,
        .op_id = key->op_id,
    };
    return new (std::nothrow) kshar_rng_s(seed_key);
}

void kshar_rng_destroy(kshar_rng_t* rng) {
    delete rng;
}

uint64_t kshar_rng_next_u64(kshar_rng_t* rng) {
    if (rng == nullptr) {
        return 0ULL;
    }
    return rng->impl.next_u64();
}

double kshar_rng_next_unit_f64(kshar_rng_t* rng) {
    if (rng == nullptr) {
        return 0.0;
    }
    return rng->impl.next_unit_f64();
}

kshar_watchdog_t* kshar_watchdog_create(uint64_t wall_timeout_ms, uint64_t max_rss_bytes,
                                        double max_temp_celsius, uint32_t poll_interval_ms) {
    const kshar::engine::WatchdogPolicy policy{
        .wall_timeout_ms = wall_timeout_ms,
        .max_rss_bytes = max_rss_bytes,
        .max_temp_celsius = max_temp_celsius,
        .poll_interval_ms = poll_interval_ms,
    };
    return new (std::nothrow) kshar_watchdog_s(policy);
}

void kshar_watchdog_destroy(kshar_watchdog_t* wd) {
    delete wd;
}

int32_t kshar_watchdog_start(kshar_watchdog_t* wd) {
    if (wd == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    try {
        return to_c_status(wd->impl.start(nullptr, nullptr));
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

void kshar_watchdog_stop(kshar_watchdog_t* wd) {
    if (wd != nullptr) {
        wd->impl.stop();
    }
}

uint8_t kshar_watchdog_should_abort(const kshar_watchdog_t* wd) {
    if (wd == nullptr) {
        return 0U;
    }
    return wd->impl.should_abort() ? 1U : 0U;
}

int32_t kshar_watchdog_abort_reason(const kshar_watchdog_t* wd) {
    if (wd == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    return to_c_status(wd->impl.abort_reason());
}

void kshar_fault_spec_init(kshar_fault_campaign_spec_t* spec) {
    if (spec == nullptr) {
        return;
    }
    std::memset(spec, 0, sizeof(*spec));
    spec->struct_size = static_cast<std::uint32_t>(sizeof(*spec));
    spec->fault_kind = KSHAR_FAULT_BIT_FLIP;
    spec->bit_region = KSHAR_REGION_ANY;
    spec->bits_per_element = 1U;
    spec->target_count = 1U;
    spec->simulated_dtype = KSHAR_DTYPE_FLOAT16;
    spec->rounding_mode = KSHAR_ROUND_NEAREST_EVEN;
    spec->random_burst_mask = 1U;
    spec->quiet_nan = 1U;
    spec->burst_bit_width = 4U;
    spec->adjacent_elements = 1U;
    spec->tile_size = 8U;
    spec->drift_scale = 1.0;
    spec->intensity = 1.0;
}

int32_t kshar_execute_fault_campaign(const kshar_tensor_view_t* view,
                                     const kshar_fault_campaign_spec_t* spec, kshar_rng_t* rng,
                                     kshar_fault_report_t* out_report) {
    if (view == nullptr || spec == nullptr || rng == nullptr || out_report == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    if (spec->struct_size != sizeof(*spec) || view->ndim > kshar::kMaxTensorDims ||
        !valid_dtype(view->dtype) || !valid_fault_kind(spec->fault_kind) ||
        !valid_bit_region(spec->bit_region) || !valid_dtype(spec->simulated_dtype) ||
        !valid_rounding_mode(spec->rounding_mode)) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }

    kshar::TensorView cpp_view{};
    cpp_view.data = view->data;
    cpp_view.dtype = static_cast<kshar::DType>(view->dtype);
    cpp_view.ndim = view->ndim;
    cpp_view.writable = (view->writable != 0U);
    for (std::size_t i = 0U; i < kshar::kMaxTensorDims; ++i) {
        cpp_view.shape[i] = view->shape[i];
        cpp_view.byte_strides[i] = view->byte_strides[i];
    }

    kshar::fault::FaultCampaignSpec cpp_spec{};
    cpp_spec.kind = static_cast<kshar::fault::FaultKind>(spec->fault_kind);

    cpp_spec.bit_flip.region = static_cast<kshar::fault::BitRegion>(spec->bit_region);
    cpp_spec.bit_flip.explicit_bit_index = spec->explicit_bit_index;
    cpp_spec.bit_flip.bits_per_element = spec->bits_per_element;
    cpp_spec.bit_flip.injection_rate = spec->injection_rate;
    cpp_spec.bit_flip.target_count = spec->target_count;

    cpp_spec.stuck_bit.region = static_cast<kshar::fault::BitRegion>(spec->bit_region);
    cpp_spec.stuck_bit.explicit_bit_index = spec->explicit_bit_index;
    cpp_spec.stuck_bit.stuck_to_one = (spec->stuck_to_one != 0U);
    cpp_spec.stuck_bit.cell_count = spec->target_count;
    cpp_spec.stuck_bit.spatial_clustering = spec->spatial_clustering;

    cpp_spec.burst.burst_bit_width = spec->burst_bit_width;
    cpp_spec.burst.adjacent_elements = spec->adjacent_elements;
    cpp_spec.burst.burst_count = spec->target_count;
    cpp_spec.burst.random_burst_mask = (spec->random_burst_mask != 0U);

    cpp_spec.decay.simulated_dtype = static_cast<kshar::DType>(spec->simulated_dtype);
    cpp_spec.decay.rounding = static_cast<kshar::fault::RoundingMode>(spec->rounding_mode);
    cpp_spec.decay.drift_scale = spec->drift_scale;
    cpp_spec.decay.flush_subnormals_to_zero = (spec->flush_subnormals_to_zero != 0U);

    cpp_spec.anomaly.kind = cpp_spec.kind;
    cpp_spec.anomaly.target_count = spec->target_count;
    cpp_spec.anomaly.intensity = spec->intensity;
    cpp_spec.anomaly.quiet_nan = (spec->quiet_nan != 0U);
    cpp_spec.anomaly.tile_size = spec->tile_size;

    try {
        kshar::fault::FaultReport rep{};
        const kshar::StatusCode rc =
            kshar::fault::execute_fault_campaign(cpp_view, cpp_spec, rng->impl, rep);
        std::memset(out_report, 0, sizeof(*out_report));
        out_report->status = to_c_status(rep.status);
        out_report->total_elements = rep.total_elements;
        out_report->elements_mutated = rep.elements_mutated;
        out_report->bits_flipped = rep.bits_flipped;
        out_report->nan_inf_induced = rep.nan_inf_induced;
        out_report->subnormals_induced = rep.subnormals_induced;
        out_report->elapsed_ns = rep.elapsed_ns;
        return to_c_status(rc);
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

void kshar_stress_spec_init(kshar_stress_spec_t* spec, uint8_t stress_kind) {
    if (spec == nullptr) {
        return;
    }
    std::memset(spec, 0, sizeof(*spec));
    spec->struct_size = static_cast<std::uint32_t>(sizeof(*spec));
    spec->stress_kind = stress_kind;
    spec->pin_threads = 1U;
    spec->duration_ms = 250U;
    spec->seed = 0x9E3779B97F4A7C15ULL;

    switch (stress_kind) {
    case KSHAR_STRESS_FALSE_SHARING:
        spec->stride_bytes = 8U;
        break;
    case KSHAR_STRESS_LOCK_CONTENTION:
        spec->primitive_or_pattern = KSHAR_PRIMITIVE_SPIN_LOCK_TTAS;
        spec->param_a = 16U;
        break;
    case KSHAR_STRESS_CACHE_LADDER:
        spec->working_set_or_span_bytes = 32ULL * 1024ULL;
        spec->stride_bytes = 64U;
        spec->param_a = 1024U;
        break;
    case KSHAR_STRESS_BRANCH_MISPREDICTION:
        spec->working_set_or_span_bytes = 4096U;
        spec->prob_param = 0.5;
        break;
    case KSHAR_STRESS_SIMD_THROUGHPUT:
        spec->param_a = 4096U;
        break;
    case KSHAR_STRESS_TLB_PRESSURE:
        spec->working_set_or_span_bytes = 64ULL * 1024ULL * 1024ULL;
        spec->stride_bytes = 4096U;
        break;
    case KSHAR_STRESS_MEMORY_BANDWIDTH:
        spec->working_set_or_span_bytes = 16ULL * 1024ULL * 1024ULL;
        break;
    default:
        break;
    }
}

int32_t kshar_run_stress(const kshar_stress_spec_t* spec, kshar_stress_result_t* out_result,
                         kshar_watchdog_t* wd) {
    if (spec == nullptr || out_result == nullptr || spec->struct_size != sizeof(*spec) ||
        !valid_stress_kind(spec->stress_kind)) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }

    kshar::engine::Watchdog* wd_ptr = (wd != nullptr) ? &wd->impl : nullptr;
    const kshar::stress::StressCommonConfig common = extract_common_stress(*spec);

    try {
        kshar::stress::StressResult res{};
        kshar::StatusCode rc = kshar::StatusCode::InvalidArgument;
        switch (static_cast<kshar::stress::StressKind>(spec->stress_kind)) {
        case kshar::stress::StressKind::FalseSharing: {
            const kshar::stress::FalseSharingSpec fs{
                .common = common,
                .padded_baseline = (spec->padded_baseline != 0U),
                .stride_bytes = spec->stride_bytes,
            };
            rc = kshar::stress::run_false_sharing(fs, res, wd_ptr);
            break;
        }
        case kshar::stress::StressKind::LockContention: {
            if (spec->primitive_or_pattern >
                static_cast<std::uint32_t>(kshar::stress::ContentionPrimitive::AtomicCas)) {
                return KSHAR_STATUS_INVALID_ARGUMENT;
            }
            const kshar::stress::LockContentionSpec lc{
                .common = common,
                .primitive =
                    static_cast<kshar::stress::ContentionPrimitive>(spec->primitive_or_pattern),
                .critical_section_work = spec->param_a,
            };
            rc = kshar::stress::run_lock_contention(lc, res, wd_ptr);
            break;
        }
        case kshar::stress::StressKind::CacheLadder: {
            const kshar::stress::CacheLadderSpec cl{
                .common = common,
                .working_set_bytes = spec->working_set_or_span_bytes,
                .stride_bytes = spec->stride_bytes,
                .hops_per_batch = spec->param_a,
            };
            rc = kshar::stress::run_cache_ladder(cl, res, wd_ptr);
            break;
        }
        case kshar::stress::StressKind::BranchMisprediction: {
            const kshar::stress::BranchMispredictionSpec bm{
                .common = common,
                .table_len = spec->working_set_or_span_bytes,
                .taken_probability = spec->prob_param,
            };
            rc = kshar::stress::run_branch_misprediction(bm, res, wd_ptr);
            break;
        }
        case kshar::stress::StressKind::SimdThroughput: {
            const kshar::stress::SimdThroughputSpec st{
                .common = common,
                .vector_elements = spec->param_a,
                .force_scalar = (spec->force_scalar != 0U),
            };
            rc = kshar::stress::run_simd_throughput(st, res, wd_ptr);
            break;
        }
        case kshar::stress::StressKind::TlbPressure: {
            const kshar::stress::TlbPressureSpec tp{
                .common = common,
                .span_bytes = spec->working_set_or_span_bytes,
                .page_stride_bytes = spec->stride_bytes,
            };
            rc = kshar::stress::run_tlb_pressure(tp, res, wd_ptr);
            break;
        }
        case kshar::stress::StressKind::MemoryBandwidth: {
            const kshar::stress::MemoryBandwidthSpec mb{
                .common = common,
                .buffer_bytes_per_thread = spec->working_set_or_span_bytes,
                .pattern = spec->primitive_or_pattern,
            };
            rc = kshar::stress::run_memory_bandwidth(mb, res, wd_ptr);
            break;
        }
        }

        std::memset(out_result, 0, sizeof(*out_result));
        out_result->status = to_c_status(res.status);
        out_result->kind = static_cast<std::uint8_t>(res.kind);
        out_result->aborted_by_watchdog = res.aborted_by_watchdog ? 1U : 0U;
        out_result->threads_used = res.threads_used;
        out_result->total_ops = res.total_ops;
        out_result->bytes_touched = res.bytes_touched;
        out_result->elapsed_ns = res.elapsed_ns;
        out_result->checksum = res.checksum;
        out_result->ops_per_sec = res.ops_per_sec;
        out_result->ns_per_op = res.ns_per_op;
        out_result->bandwidth_gbps = res.bandwidth_gbps;
        return to_c_status(rc);
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

uint32_t kshar_crc32c(const void* data, size_t len) {
    return kshar::telemetry::crc32c(data, len);
}

kshar_hdr_t* kshar_hdr_create(uint64_t lowest_discernible, uint64_t highest_trackable,
                              uint8_t significant_digits) {
    const kshar::telemetry::HdrHistogramConfig cfg{
        .lowest_discernible_value = lowest_discernible,
        .highest_trackable_value = highest_trackable,
        .significant_digits = significant_digits,
    };
    auto* ptr = new (std::nothrow) kshar_hdr_s(cfg);
    if (ptr != nullptr && !ptr->impl.is_valid()) {
        delete ptr;
        return nullptr;
    }
    return ptr;
}

void kshar_hdr_destroy(kshar_hdr_t* hdr) {
    delete hdr;
}

uint8_t kshar_hdr_record(kshar_hdr_t* hdr, uint64_t value, uint64_t count) {
    if (hdr == nullptr) {
        return 0U;
    }
    return hdr->impl.record(value, count) ? 1U : 0U;
}

int32_t kshar_hdr_summarize(const kshar_hdr_t* hdr, kshar_hdr_summary_t* out_summary) {
    if (hdr == nullptr || out_summary == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    const kshar::telemetry::HdrSummary sum = hdr->impl.summarize();
    out_summary->total_count = sum.total_count;
    out_summary->min_value = sum.min_value;
    out_summary->max_value = sum.max_value;
    out_summary->mean = sum.mean;
    out_summary->stddev = sum.stddev;
    out_summary->p50 = sum.p50;
    out_summary->p95 = sum.p95;
    out_summary->p99 = sum.p99;
    out_summary->p99_9 = sum.p99_9;
    out_summary->p99_99 = sum.p99_99;
    return KSHAR_STATUS_OK;
}

kshar_trace_writer_t* kshar_trace_writer_create(size_t flush_threshold_events) {
    return new (std::nothrow) kshar_trace_writer_s(flush_threshold_events);
}

void kshar_trace_writer_destroy(kshar_trace_writer_t* writer) {
    delete writer;
}

int32_t kshar_trace_writer_open(kshar_trace_writer_t* writer, const char* path,
                                uint64_t campaign_seed, uint64_t run_id) {
    if (writer == nullptr || path == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    try {
        return to_c_status(writer->impl.open(path, campaign_seed, run_id, 0U));
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

int32_t kshar_trace_writer_write_hdr_summary(kshar_trace_writer_t* writer,
                                               const kshar_hdr_summary_t* summary) {
    if (writer == nullptr || summary == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    const kshar::telemetry::HdrSummary cpp_sum{
        .total_count = summary->total_count,
        .min_value = summary->min_value,
        .max_value = summary->max_value,
        .mean = summary->mean,
        .stddev = summary->stddev,
        .p50 = summary->p50,
        .p95 = summary->p95,
        .p99 = summary->p99,
        .p99_9 = summary->p99_9,
        .p99_99 = summary->p99_99,
    };
    try {
        return to_c_status(writer->impl.write_hdr_summary(cpp_sum));
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

int32_t kshar_trace_writer_write_metadata(kshar_trace_writer_t* writer, const char* utf8_metadata) {
    if (writer == nullptr || utf8_metadata == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    try {
        return to_c_status(writer->impl.write_metadata(utf8_metadata));
    } catch (const std::bad_alloc&) {
        return KSHAR_STATUS_MEMORY_LIMIT_EXCEEDED;
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}

int32_t kshar_trace_writer_close(kshar_trace_writer_t* writer) {
    if (writer == nullptr) {
        return KSHAR_STATUS_INVALID_ARGUMENT;
    }
    try {
        return to_c_status(writer->impl.close());
    } catch (...) {
        return KSHAR_STATUS_INTERNAL_ERROR;
    }
}
