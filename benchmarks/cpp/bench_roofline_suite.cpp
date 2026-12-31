// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"
#include "kshar/types.hpp"

#include "bench_common.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

using kshar::StatusCode;
using kshar::bench::CommonBenchOptions;
using kshar::stress::BranchMispredictionSpec;
using kshar::stress::CacheLadderSpec;
using kshar::stress::MemoryBandwidthSpec;
using kshar::stress::SimdThroughputSpec;
using kshar::stress::StressResult;
using kshar::stress::TlbPressureSpec;

void print_stress_metric(std::string_view label, const StressResult& res,
                         double arithmetic_intensity, bool json_mode) noexcept {
    const double gib_per_sec =
        static_cast<double>(res.bytes_touched) /
        (static_cast<double>(std::max<std::uint64_t>(res.elapsed_ns, 1U)) * 1.073741824);
    const double attained_gflops =
        (arithmetic_intensity > 0.0) ? (gib_per_sec * 1.073741824 * arithmetic_intensity) : 0.0;
    if (json_mode) {
        std::printf(
            "{\"kernel\":\"%.*s\",\"threads\":%u,\"ops\":%llu,\"bytes\":%llu,"
            "\"elapsed_ns\":%llu,\"ops_per_sec\":%.2f,\"ns_per_op\":%.2f,"
            "\"gbps\":%.4f,\"gib_per_sec\":%.4f,\"gflops\":%.3f,\"ai\":%.3f}\n",
            static_cast<int>(label.size()), label.data(), res.threads_used,
            static_cast<unsigned long long>(res.total_ops),
            static_cast<unsigned long long>(res.bytes_touched),
            static_cast<unsigned long long>(res.elapsed_ns), res.ops_per_sec, res.ns_per_op,
            res.bandwidth_gbps, gib_per_sec, attained_gflops, arithmetic_intensity);
    } else {
        std::printf("bench=%-28.*s thr=%-2u ns/op=%7.2f gbps=%7.3f gflops=%7.2f ai=%.2f\n",
                    static_cast<int>(label.size()), label.data(), res.threads_used, res.ns_per_op,
                    res.bandwidth_gbps, attained_gflops, arithmetic_intensity);
    }
}

void bench_cache_hierarchy_ladder(const CommonBenchOptions& opts) {
    constexpr std::array<std::uint64_t, 6> kWorkingSets{{
        8ULL * 1024ULL,
        32ULL * 1024ULL,
        256ULL * 1024ULL,
        1024ULL * 1024ULL,
        4ULL * 1024ULL * 1024ULL,
        16ULL * 1024ULL * 1024ULL,
    }};

    for (const std::uint64_t ws_bytes : kWorkingSets) {
        CacheLadderSpec spec{};
        spec.common.threads = 1U;
        spec.common.duration_ms = opts.duration_ms;
        spec.common.max_iterations = opts.iterations * 256U;
        spec.common.pin_threads = opts.pin_threads;
        spec.common.seed = opts.seed;
        spec.working_set_bytes = ws_bytes;
        spec.stride_bytes = 64U;
        spec.hops_per_batch = 512U;

        StressResult res{};
        if (kshar::stress::run_cache_ladder(spec, res) == StatusCode::Ok) {
            const std::uint64_t kb = ws_bytes / 1024ULL;
            const std::string lbl = "cache_ladder_" + std::to_string(kb) + "kib";
            print_stress_metric(lbl, res, 0.0, opts.json_output);
        }
    }
}

void bench_compute_vs_bandwidth_roofline(std::uint32_t threads, const CommonBenchOptions& opts) {
    double peak_compute_gflops = 0.0;
    double peak_bandwidth_gbps = 0.0;

    for (const bool force_scalar : {true, false}) {
        SimdThroughputSpec simd{};
        simd.common.threads = threads;
        simd.common.duration_ms = opts.duration_ms;
        simd.common.max_iterations = opts.iterations * 64U;
        simd.common.pin_threads = opts.pin_threads;
        simd.common.seed = opts.seed;
        simd.vector_elements = 4096U;
        simd.force_scalar = force_scalar;

        StressResult res{};
        if (kshar::stress::run_simd_throughput(simd, res) == StatusCode::Ok) {
            const double secs =
                static_cast<double>(std::max<std::uint64_t>(res.elapsed_ns, 1U)) * 1.0e-9;
            const double flops_est = static_cast<double>(res.total_ops) * 8.0;
            const double gflops = (flops_est / secs) * 1.0e-9;
            peak_compute_gflops = std::max(peak_compute_gflops, gflops);
            const char* lbl = force_scalar ? "simd_scalar_baseline" : "simd_vectorized";
            print_stress_metric(lbl, res, 8.0, opts.json_output);
        }
    }

    for (std::uint32_t pattern = 0U; pattern < 4U; ++pattern) {
        MemoryBandwidthSpec bw{};
        bw.common.threads = threads;
        bw.common.duration_ms = opts.duration_ms;
        bw.common.max_iterations = std::max<std::size_t>(16U, opts.iterations);
        bw.common.pin_threads = opts.pin_threads;
        bw.common.seed = opts.seed + pattern;
        bw.buffer_bytes_per_thread = 2ULL * 1024ULL * 1024ULL;
        bw.pattern = pattern;

        StressResult res{};
        if (kshar::stress::run_memory_bandwidth(bw, res) == StatusCode::Ok) {
            peak_bandwidth_gbps = std::max(peak_bandwidth_gbps, res.bandwidth_gbps);
            const std::string lbl = "stream_pattern_" + std::to_string(pattern);
            print_stress_metric(lbl, res, 0.25, opts.json_output);
        }
    }

    const double ridge =
        (peak_bandwidth_gbps > 0.0) ? (peak_compute_gflops / peak_bandwidth_gbps) : 0.0;
    if (opts.json_output) {
        std::printf(
            "{\"roofline_summary\":{\"peak_compute_gflops\":%.3f,"
            "\"peak_bandwidth_gbps\":%.4f,\"ridge_point_flop_per_byte\":%.3f}}\n",
            peak_compute_gflops, peak_bandwidth_gbps, ridge);
    } else {
        std::printf("roofline_ceiling peak_compute=%.2f GFLOP/s peak_bw=%.3f GB/s "
                    "ridge=%.2f FLOP/B\n",
                    peak_compute_gflops, peak_bandwidth_gbps, ridge);
    }
}

void bench_branch_and_tlb(std::uint32_t threads, const CommonBenchOptions& opts) {
    constexpr std::array<double, 3> kTakenProbs{{0.0, 0.5, 0.9}};
    for (const double prob : kTakenProbs) {
        BranchMispredictionSpec bspec{};
        bspec.common.threads = 1U;
        bspec.common.duration_ms = opts.duration_ms;
        bspec.common.max_iterations = opts.iterations * 64U;
        bspec.common.pin_threads = opts.pin_threads;
        bspec.common.seed = opts.seed;
        bspec.table_len = 4096U;
        bspec.taken_probability = prob;

        StressResult res{};
        if (kshar::stress::run_branch_misprediction(bspec, res) == StatusCode::Ok) {
            const int pct = static_cast<int>(prob * 100.0);
            const std::string lbl = "branch_prob_" + std::to_string(pct) + "pct";
            print_stress_metric(lbl, res, 0.0, opts.json_output);
        }
    }

    TlbPressureSpec tspec{};
    tspec.common.threads = std::min<std::uint32_t>(threads, 2U);
    tspec.common.duration_ms = opts.duration_ms;
    tspec.common.max_iterations = opts.iterations * 32U;
    tspec.common.pin_threads = opts.pin_threads;
    tspec.common.seed = opts.seed;
    tspec.span_bytes = 16ULL * 1024ULL * 1024ULL;
    tspec.page_stride_bytes = 4096U;

    StressResult tlb_res{};
    if (kshar::stress::run_tlb_pressure(tspec, tlb_res) == StatusCode::Ok) {
        print_stress_metric("tlb_4k_page_walk", tlb_res, 0.0, opts.json_output);
    }
}

} // namespace

int main(int argc, char** argv) {
    CommonBenchOptions opts{};
    if (!kshar::bench::parse_common_flags(
            argc, argv, "Kshar C++20 Memory Hierarchy and Williams Roofline Suite", opts)) {
        return 1;
    }
    if (opts.help_requested) {
        kshar::bench::print_common_usage(
            (argc > 0) ? argv[0] : nullptr,
            "Kshar C++20 Memory Hierarchy and Williams Roofline Suite");
        return 0;
    }

    const kshar::hal::TopologyInfo topo = kshar::hal::probe_topology();
    const kshar::hal::TimerCalibration cal = kshar::hal::timer_calibration();
    kshar::bench::print_host_banner("bench_roofline_suite", topo, cal);

    const std::uint32_t threads =
        std::min<std::uint32_t>(opts.max_threads, std::max<std::uint32_t>(1U, topo.logical_cores));

    bench_cache_hierarchy_ladder(opts);
    bench_compute_vs_bandwidth_roofline(threads, opts);
    bench_branch_and_tlb(threads, opts);
    return 0;
}
