// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/hal.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string_view>

namespace kshar::bench {

struct CommonBenchOptions {
    std::size_t elements = 65'536U;
    std::size_t iterations = 64U;
    std::size_t warmup = 8U;
    std::size_t samples = 20'000U;
    std::uint32_t max_threads = 4U;
    std::uint64_t duration_ms = 25U;
    std::uint64_t seed = 0x517CC1B727220A95ULL;
    bool pin_threads = false;
    bool json_output = false;
    bool help_requested = false;
};

[[nodiscard]] inline bool parse_u64_flag(const char* raw, std::uint64_t& out_val) noexcept {
    if (raw == nullptr || *raw == '\0') {
        return false;
    }
    char* end_ptr = nullptr;
    errno = 0;
    const unsigned long long parsed = std::strtoull(raw, &end_ptr, 10);
    if (errno != 0 || end_ptr == nullptr || *end_ptr != '\0') {
        return false;
    }
    out_val = static_cast<std::uint64_t>(parsed);
    return true;
}

inline void print_common_usage(const char* prog_name, std::string_view suite_desc) noexcept {
    const char* name = (prog_name != nullptr) ? prog_name : "kshar_bench";
    std::printf(
        "Usage: %s [--elements N] [--iterations N] [--warmup N] [--samples N] "
        "[--threads N] [--duration-ms N] [--seed N] [--pin|--no-pin] [--json] [--help]\n"
        "Suite: %.*s\n",
        name, static_cast<int>(suite_desc.size()), suite_desc.data());
}

[[nodiscard]] inline bool parse_common_flags(int argc, char** argv, std::string_view suite_desc,
                                             CommonBenchOptions& opts) noexcept {
    if (argc <= 0 || argv == nullptr) {
        return true;
    }
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    for (std::size_t idx = 1U; idx < args.size(); ++idx) {
        const std::string_view arg(args[idx]);
        if (arg == "--help" || arg == "-h") {
            opts.help_requested = true;
            return true;
        }
        if (arg == "--json") {
            opts.json_output = true;
            continue;
        }
        if (arg == "--pin") {
            opts.pin_threads = true;
            continue;
        }
        if (arg == "--no-pin") {
            opts.pin_threads = false;
            continue;
        }
        if (idx + 1U >= args.size()) {
            print_common_usage(args[0], suite_desc);
            return false;
        }
        std::uint64_t parsed = 0U;
        if (!parse_u64_flag(args[++idx], parsed)) {
            print_common_usage(args[0], suite_desc);
            return false;
        }
        if (arg == "--elements" && parsed >= 16U) {
            opts.elements = static_cast<std::size_t>(parsed);
        } else if (arg == "--iterations" && parsed >= 1U) {
            opts.iterations = static_cast<std::size_t>(parsed);
        } else if (arg == "--warmup") {
            opts.warmup = static_cast<std::size_t>(parsed);
        } else if (arg == "--samples" && parsed >= 1U) {
            opts.samples = static_cast<std::size_t>(parsed);
        } else if (arg == "--threads" && parsed >= 1U) {
            opts.max_threads = static_cast<std::uint32_t>(std::min<std::uint64_t>(parsed, 256ULL));
        } else if (arg == "--duration-ms" && parsed >= 1U) {
            opts.duration_ms = parsed;
        } else if (arg == "--seed") {
            opts.seed = parsed;
        } else {
            print_common_usage(args[0], suite_desc);
            return false;
        }
    }
    return true;
}

template <typename T> inline void do_not_optimize_sink(T value) noexcept {
    volatile T sink = value;
    static_cast<void>(sink);
}

inline void print_host_banner(std::string_view suite_name, const hal::TopologyInfo& topo,
                              const hal::TimerCalibration& cal) noexcept {
    std::printf("{\"suite\":\"%.*s\",\"os\":\"%s\",\"arch\":\"%s\",\"logical_cores\":%u,"
                "\"physical_cores\":%u,\"avx2\":%s,\"neon\":%s,\"clock\":\"%s\"}\n",
                static_cast<int>(suite_name.size()), suite_name.data(), topo.os_name.c_str(),
                topo.arch_name.c_str(), topo.logical_cores, topo.physical_cores,
                topo.has_avx2 ? "true" : "false", topo.has_neon ? "true" : "false",
                hal::clock_source_name(cal.source));
}

inline void print_hdr_metrics_row(std::string_view benchmark_name,
                                  const telemetry::HdrSummary& summary, double ops_per_sec,
                                  double gib_per_sec, bool json_mode) noexcept {
    if (json_mode) {
        std::printf(
            "{\"benchmark\":\"%.*s\",\"count\":%llu,\"min_ns\":%llu,\"p50_ns\":%.2f,"
            "\"p95_ns\":%.2f,\"p99_ns\":%.2f,\"p99_9_ns\":%.2f,\"max_ns\":%llu,"
            "\"ops_per_sec\":%.2f,\"gib_per_sec\":%.4f}\n",
            static_cast<int>(benchmark_name.size()), benchmark_name.data(),
            static_cast<unsigned long long>(summary.total_count),
            static_cast<unsigned long long>(summary.min_value), summary.p50, summary.p95,
            summary.p99, summary.p99_9, static_cast<unsigned long long>(summary.max_value),
            ops_per_sec, gib_per_sec);
    } else {
        std::printf("bench=%-34.*s n=%-6llu p50=%7.1fns p99=%8.1fns "
                    "ops/s=%12.1f bw=%.4f GiB/s\n",
                    static_cast<int>(benchmark_name.size()), benchmark_name.data(),
                    static_cast<unsigned long long>(summary.total_count), summary.p50, summary.p99,
                    ops_per_sec, gib_per_sec);
    }
}

} // namespace kshar::bench
