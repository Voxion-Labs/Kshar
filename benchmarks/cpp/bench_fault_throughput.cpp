// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"

#include "bench_common.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

using kshar::DeterministicRng;
using kshar::DType;
using kshar::StatusCode;
using kshar::TensorView;
using kshar::bench::CommonBenchOptions;
using kshar::fault::BitFlipSpec;
using kshar::fault::BitRegion;
using kshar::fault::BurstFaultSpec;
using kshar::fault::FaultCampaignSpec;
using kshar::fault::FaultKind;
using kshar::fault::FaultReport;
using kshar::fault::PrecisionDecaySpec;
using kshar::fault::RoundingMode;
using kshar::fault::StuckBitSpec;
using kshar::fault::SyntheticAnomalySpec;
using kshar::telemetry::HdrHistogram;
using kshar::telemetry::HdrHistogramConfig;
using kshar::telemetry::HdrSummary;

struct DtypeMeta {
    DType dtype = DType::Float32;
    const char* label = "float32";
};

constexpr std::array<DtypeMeta, 10> kAllDtypes{{
    {DType::Float64, "float64"},
    {DType::Float32, "float32"},
    {DType::Float16, "float16"},
    {DType::BFloat16, "bfloat16"},
    {DType::Float8E4M3, "float8_e4m3"},
    {DType::Float8E5M2, "float8_e5m2"},
    {DType::Int32, "int32"},
    {DType::Int16, "int16"},
    {DType::Int8, "int8"},
    {DType::UInt8, "uint8"},
}};

struct ThroughputSummary {
    std::string label;
    HdrSummary latency{};
    double elements_per_sec = 0.0;
    double gib_per_sec = 0.0;
    double flips_per_sec = 0.0;
    std::uint64_t total_mutated = 0U;
    std::uint64_t total_bits = 0U;
};

void seed_buffer_pattern(std::vector<std::uint8_t>& storage, DType dtype,
                         std::size_t elements) noexcept {
    const std::size_t elem_bytes = kshar::dtype_size_bytes(dtype);
    storage.assign(elements * elem_bytes, 0U);
    if (dtype == DType::Float64) {
        for (std::size_t i = 0U; i < elements; ++i) {
            const double v = 1.25 + static_cast<double>(i & 255U) * 0.0625;
            const std::uint64_t bits = std::bit_cast<std::uint64_t>(v);
            std::memcpy(storage.data() + (i * elem_bytes), &bits, elem_bytes);
        }
        return;
    }
    if (dtype == DType::Float32) {
        for (std::size_t i = 0U; i < elements; ++i) {
            const float v = 1.25F + static_cast<float>(i & 255U) * 0.0625F;
            const std::uint32_t bits = std::bit_cast<std::uint32_t>(v);
            std::memcpy(storage.data() + (i * elem_bytes), &bits, elem_bytes);
        }
        return;
    }
    for (std::size_t i = 0U; i < elements; ++i) {
        const std::uint16_t raw16 = static_cast<std::uint16_t>(0x3C00U + (i & 63U));
        if (elem_bytes == 2U) {
            std::memcpy(storage.data() + (i * elem_bytes), &raw16, 2U);
        } else if (elem_bytes == 4U) {
            const std::uint32_t raw32 = static_cast<std::uint32_t>(i + 1U);
            std::memcpy(storage.data() + (i * elem_bytes), &raw32, 4U);
        } else {
            storage[i] = static_cast<std::uint8_t>(0x3CU + (i & 31U));
        }
    }
}

[[nodiscard]] TensorView make_contiguous_view(std::vector<std::uint8_t>& storage, DType dtype,
                                            std::size_t elements) noexcept {
    const std::size_t elem_bytes = kshar::dtype_size_bytes(dtype);
    TensorView tv{};
    tv.data = storage.data();
    tv.dtype = dtype;
    tv.ndim = 1U;
    tv.writable = true;
    tv.shape[0] = static_cast<std::int64_t>(elements);
    tv.byte_strides[0] = static_cast<std::int64_t>(elem_bytes);
    return tv;
}

[[nodiscard]] TensorView make_strided_2d_view(std::vector<std::uint8_t>& storage, DType dtype,
                                            std::size_t rows, std::size_t cols) noexcept {
    const std::size_t elem_bytes = kshar::dtype_size_bytes(dtype);
    TensorView tv{};
    tv.data = storage.data();
    tv.dtype = dtype;
    tv.ndim = 2U;
    tv.writable = true;
    tv.shape[0] = static_cast<std::int64_t>(rows);
    tv.shape[1] = static_cast<std::int64_t>(cols);
    tv.byte_strides[0] = static_cast<std::int64_t>(cols * elem_bytes * 2U);
    tv.byte_strides[1] = static_cast<std::int64_t>(elem_bytes * 2U);
    return tv;
}

[[nodiscard]] ThroughputSummary run_campaign_bench(std::string_view label, DType dtype,
                                                   std::size_t elements, bool strided_2d,
                                                   const FaultCampaignSpec& spec,
                                                   const CommonBenchOptions& opts) {
    const std::size_t backing_elems = strided_2d ? (elements * 2U) : elements;
    std::vector<std::uint8_t> storage;
    seed_buffer_pattern(storage, dtype, backing_elems);

    const std::size_t rows = 64U;
    const std::size_t cols = std::max<std::size_t>(1U, elements / rows);
    const std::size_t active_elems = strided_2d ? (rows * cols) : elements;
    const TensorView tv = strided_2d ? make_strided_2d_view(storage, dtype, rows, cols)
                                     : make_contiguous_view(storage, dtype, elements);

    for (std::size_t w = 0U; w < opts.warmup; ++w) {
        DeterministicRng rng(opts.seed + static_cast<std::uint64_t>(w));
        FaultReport rep{};
        static_cast<void>(kshar::fault::execute_fault_campaign(tv, spec, rng, rep));
        if (spec.kind == FaultKind::NanCascade || spec.kind == FaultKind::SubnormalStorm) {
            seed_buffer_pattern(storage, dtype, backing_elems);
        }
    }

    HdrHistogram hist(HdrHistogramConfig{1U, 60'000'000'000ULL, 3U});
    std::uint64_t total_mutated = 0U;
    std::uint64_t total_bits = 0U;
    std::uint64_t total_wall_ns = 0U;

    for (std::size_t iter = 0U; iter < opts.iterations; ++iter) {
        if (spec.kind == FaultKind::NanCascade || spec.kind == FaultKind::SubnormalStorm ||
            spec.kind == FaultKind::PrecisionDecay) {
            seed_buffer_pattern(storage, dtype, backing_elems);
        }
        DeterministicRng rng(opts.seed + 1000ULL + static_cast<std::uint64_t>(iter));
        FaultReport rep{};
        const std::uint64_t t0 = kshar::hal::monotonic_ns();
        const StatusCode rc = kshar::fault::execute_fault_campaign(tv, spec, rng, rep);
        const std::uint64_t t1 = kshar::hal::monotonic_ns();
        if (rc != StatusCode::Ok) {
            continue;
        }
        const std::uint64_t ns = std::max<std::uint64_t>(1U, (t1 >= t0) ? (t1 - t0) : 1U);
        total_wall_ns += ns;
        total_mutated += rep.elements_mutated;
        total_bits += rep.bits_flipped;
        static_cast<void>(hist.record(std::min<std::uint64_t>(ns, 60'000'000'000ULL)));
    }

    const double secs = static_cast<double>(std::max<std::uint64_t>(total_wall_ns, 1U)) * 1.0e-9;
    const double total_scanned = static_cast<double>(active_elems) *
                                 static_cast<double>(std::max<std::size_t>(opts.iterations, 1U));
    const double bytes_scanned =
        total_scanned * static_cast<double>(kshar::dtype_size_bytes(dtype));
    const double gib_denom = static_cast<double>(1ULL << 30U);

    ThroughputSummary out{};
    out.label = std::string(label);
    out.latency = hist.summarize();
    out.elements_per_sec = total_scanned / secs;
    out.gib_per_sec = bytes_scanned / (secs * gib_denom);
    out.flips_per_sec = static_cast<double>(total_bits) / secs;
    out.total_mutated = total_mutated;
    out.total_bits = total_bits;
    return out;
}

void emit_summary(const ThroughputSummary& s, bool json_mode) noexcept {
    if (json_mode) {
        std::printf(
            "{\"benchmark\":\"%s\",\"p50_ns\":%.2f,\"p99_ns\":%.2f,\"elem_per_sec\":%.1f,"
            "\"flips_per_sec\":%.1f,\"gib_per_sec\":%.4f,\"mutated\":%llu,\"bits\":%llu}\n",
            s.label.c_str(), s.latency.p50, s.latency.p99, s.elements_per_sec, s.flips_per_sec,
            s.gib_per_sec, static_cast<unsigned long long>(s.total_mutated),
            static_cast<unsigned long long>(s.total_bits));
    } else {
        std::printf("bench=%-34s p50=%8.1fns p99=%9.1fns elem/s=%12.0f bw=%.4f GiB/s "
                    "bits=%llu\n",
                    s.label.c_str(), s.latency.p50, s.latency.p99, s.elements_per_sec,
                    s.gib_per_sec, static_cast<unsigned long long>(s.total_bits));
    }
}

void bench_all_dtype_bitflips(const CommonBenchOptions& opts) {
    FaultCampaignSpec rate_spec{};
    rate_spec.kind = FaultKind::BitFlip;
    rate_spec.bit_flip.region = BitRegion::Any;
    rate_spec.bit_flip.injection_rate = 0.01;
    rate_spec.bit_flip.bits_per_element = 1U;

    for (const DtypeMeta& meta : kAllDtypes) {
        const std::string lbl = std::string("bitflip_rate_any_") + meta.label;
        const ThroughputSummary s =
            run_campaign_bench(lbl, meta.dtype, opts.elements, false, rate_spec, opts);
        emit_summary(s, opts.json_output);
    }

    FaultCampaignSpec exp_spec{};
    exp_spec.kind = FaultKind::BitFlip;
    exp_spec.bit_flip.region = BitRegion::Exponent;
    exp_spec.bit_flip.target_count = 64U;
    exp_spec.bit_flip.bits_per_element = 1U;

    for (const DtypeMeta& meta : kAllDtypes) {
        if (!kshar::dtype_is_floating(meta.dtype)) {
            continue;
        }
        const std::string lbl = std::string("bitflip_kshot_exp_") + meta.label;
        const ThroughputSummary s =
            run_campaign_bench(lbl, meta.dtype, opts.elements, false, exp_spec, opts);
        emit_summary(s, opts.json_output);
    }
}

void bench_strided_and_models(const CommonBenchOptions& opts) {
    FaultCampaignSpec rate_f32{};
    rate_f32.kind = FaultKind::BitFlip;
    rate_f32.bit_flip.region = BitRegion::Exponent;
    rate_f32.bit_flip.injection_rate = 0.01;
    emit_summary(run_campaign_bench("strided_2d_bitflip_f32", DType::Float32, opts.elements, true,
                                    rate_f32, opts),
                 opts.json_output);

    FaultCampaignSpec stuck_spec{};
    stuck_spec.kind = FaultKind::StuckAtZero;
    stuck_spec.stuck_bit.region = BitRegion::Mantissa;
    stuck_spec.stuck_bit.cell_count = 128U;
    stuck_spec.stuck_bit.spatial_clustering = 0.25;
    emit_summary(run_campaign_bench("stuck_zero_mantissa_f32", DType::Float32, opts.elements, false,
                                    stuck_spec, opts),
                 opts.json_output);

    FaultCampaignSpec burst_spec{};
    burst_spec.kind = FaultKind::Burst;
    burst_spec.burst.burst_bit_width = 4U;
    burst_spec.burst.adjacent_elements = 4U;
    burst_spec.burst.burst_count = 32U;
    emit_summary(run_campaign_bench("burst_4b_4elem_f32", DType::Float32, opts.elements, false,
                                    burst_spec, opts),
                 opts.json_output);

    FaultCampaignSpec decay_bf16{};
    decay_bf16.kind = FaultKind::PrecisionDecay;
    decay_bf16.decay.simulated_dtype = DType::BFloat16;
    decay_bf16.decay.rounding = RoundingMode::NearestEven;
    decay_bf16.decay.drift_scale = 1.0;
    emit_summary(run_campaign_bench("decay_f32_to_bf16_rne", DType::Float32, opts.elements, false,
                                    decay_bf16, opts),
                 opts.json_output);

    FaultCampaignSpec decay_stochastic{};
    decay_stochastic.kind = FaultKind::PrecisionDecay;
    decay_stochastic.decay.simulated_dtype = DType::Float16;
    decay_stochastic.decay.rounding = RoundingMode::Stochastic;
    decay_stochastic.decay.drift_scale = 1.0;
    emit_summary(run_campaign_bench("decay_f32_to_f16_stoch", DType::Float32, opts.elements, false,
                                    decay_stochastic, opts),
                 opts.json_output);

    FaultCampaignSpec nan_cascade{};
    nan_cascade.kind = FaultKind::NanCascade;
    nan_cascade.anomaly.target_count = 32U;
    nan_cascade.anomaly.tile_size = 4U;
    emit_summary(run_campaign_bench("anomaly_nan_cascade_f32", DType::Float32, opts.elements, false,
                                    nan_cascade, opts),
                 opts.json_output);

    FaultCampaignSpec bit_rot{};
    bit_rot.kind = FaultKind::BitRot;
    bit_rot.anomaly.target_count = 128U;
    bit_rot.anomaly.intensity = 0.05;
    emit_summary(
        run_campaign_bench("anomaly_bit_rot_f32", DType::Float32, opts.elements, false, bit_rot,
                           opts),
        opts.json_output);
}

} // namespace

int main(int argc, char** argv) {
    CommonBenchOptions opts{};
    if (!kshar::bench::parse_common_flags(
            argc, argv, "Kshar C++20 IEEE-754 and Integer Fault Injection Benchmark", opts)) {
        return 1;
    }
    if (opts.help_requested) {
        kshar::bench::print_common_usage(
            (argc > 0) ? argv[0] : nullptr,
            "Kshar C++20 IEEE-754 and Integer Fault Injection Benchmark");
        return 0;
    }

    const kshar::hal::TopologyInfo topo = kshar::hal::probe_topology();
    const kshar::hal::TimerCalibration cal = kshar::hal::timer_calibration();
    kshar::bench::print_host_banner("bench_fault_throughput", topo, cal);

    bench_all_dtype_bitflips(opts);
    bench_strided_and_models(opts);
    return 0;
}
