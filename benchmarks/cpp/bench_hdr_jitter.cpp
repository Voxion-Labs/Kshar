// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"
#include "kshar/watchdog.hpp"

#include "bench_common.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using kshar::StatusCode;
using kshar::bench::CommonBenchOptions;
using kshar::engine::SandboxResult;
using kshar::hal::TimerCalibration;
using kshar::telemetry::EventKind;
using kshar::telemetry::HdrHistogram;
using kshar::telemetry::HdrHistogramConfig;
using kshar::telemetry::HdrSummary;
using kshar::telemetry::TelemetryEvent;
using kshar::telemetry::TraceReader;
using kshar::telemetry::TraceStreamData;
using kshar::telemetry::TraceWriter;

void bench_timer_floor_and_rfc3550_jitter(const CommonBenchOptions& opts,
                                          const TimerCalibration& cal) {
    HdrHistogram hist(HdrHistogramConfig{1U, 60'000'000'000ULL, 3U});
    double smoothed_jitter_ns = 0.0;
    std::uint64_t prev_sample_ns = 0U;
    bool have_prev = false;

    for (std::size_t w = 0U; w < opts.warmup * 16U; ++w) {
        const std::uint64_t t0 = kshar::hal::read_serialized_ticks_start();
        const std::uint64_t t1 = kshar::hal::read_serialized_ticks_end();
        kshar::bench::do_not_optimize_sink(t1 - t0);
    }

    const std::uint64_t wall_t0 = kshar::hal::monotonic_ns();
    for (std::size_t s = 0U; s < opts.samples; ++s) {
        const std::uint64_t t0 = kshar::hal::read_serialized_ticks_start();
        const std::uint64_t t1 = kshar::hal::read_serialized_ticks_end();
        const std::uint64_t ns = std::max<std::uint64_t>(
            1U, kshar::hal::ticks_to_ns((t1 >= t0) ? (t1 - t0) : 0U, cal));
        static_cast<void>(hist.record(std::min<std::uint64_t>(ns, 60'000'000'000ULL)));
        if (have_prev) {
            const double diff =
                std::fabs(static_cast<double>(ns) - static_cast<double>(prev_sample_ns));
            smoothed_jitter_ns += (diff - smoothed_jitter_ns) / 16.0;
        }
        prev_sample_ns = ns;
        have_prev = true;
    }
    const std::uint64_t wall_t1 = kshar::hal::monotonic_ns();
    const double secs =
        static_cast<double>(std::max<std::uint64_t>(wall_t1 - wall_t0, 1U)) * 1.0e-9;
    const HdrSummary summary = hist.summarize();
    const double ops_per_sec = static_cast<double>(opts.samples) / secs;
    const double tail_ratio = (summary.p50 > 0.0) ? (summary.p99 / summary.p50) : 1.0;

    kshar::bench::print_hdr_metrics_row("hal_serialized_timer_read", summary, ops_per_sec, 0.0,
                                        opts.json_output);
    if (opts.json_output) {
        std::printf("{\"timer_jitter_ns\":%.3f,\"tail_p99_p50_ratio\":%.3f}\n",
                    smoothed_jitter_ns, tail_ratio);
    } else {
        std::printf("timer_rfc3550_jitter=%.2fns tail_amp_p99_p50=%.2fx\n",
                    smoothed_jitter_ns, tail_ratio);
    }
}

void bench_hdr_histogram_precision(const CommonBenchOptions& opts) {
    constexpr std::array<std::uint8_t, 3> kPrecisions{{1U, 2U, 3U}};
    for (const std::uint8_t prec : kPrecisions) {
        HdrHistogram hist(HdrHistogramConfig{1U, 100'000'000ULL, prec});
        const std::uint64_t t0 = kshar::hal::monotonic_ns();
        for (std::size_t i = 0U; i < opts.samples; ++i) {
            const std::uint64_t sample_v = 10U + ((static_cast<std::uint64_t>(i) * 2654435761ULL) &
                                                  0xFFFFULL);
            kshar::bench::do_not_optimize_sink(hist.record(sample_v));
        }
        const std::uint64_t t1 = kshar::hal::monotonic_ns();
        const double secs = static_cast<double>(std::max<std::uint64_t>(t1 - t0, 1U)) * 1.0e-9;
        const std::string lbl = "hdr_record_p" + std::to_string(prec);
        kshar::bench::print_hdr_metrics_row(lbl, hist.summarize(),
                                            static_cast<double>(opts.samples) / secs, 0.0,
                                            opts.json_output);
    }
}

void bench_trace_serialization(const CommonBenchOptions& opts) {
    const std::size_t event_count = std::max<std::size_t>(256U, opts.samples / 4U);
    std::vector<TelemetryEvent> events(event_count);
    for (std::size_t i = 0U; i < event_count; ++i) {
        events[i].timestamp_ns = 1'000'000ULL + static_cast<std::uint64_t>(i) * 19ULL;
        events[i].run_id = 77ULL;
        events[i].op_id = static_cast<std::uint64_t>(i);
        events[i].payload_u64 = 0xA5A50000ULL ^ static_cast<std::uint64_t>(i);
        events[i].metric_value = static_cast<double>(i) * 0.125;
        events[i].kind = EventKind::LatencySample;
        events[i].status = static_cast<std::uint8_t>(StatusCode::Ok);
        events[i].seq = static_cast<std::uint64_t>(i);
    }

    std::vector<std::uint8_t> encoded;
    const std::uint64_t w_t0 = kshar::hal::monotonic_ns();
    {
        TraceWriter writer(256U);
        if (writer.open_memory(&encoded, opts.seed, 77ULL, w_t0) == StatusCode::Ok) {
            static_cast<void>(writer.write_events(events.data(), events.size()));
            static_cast<void>(writer.close());
        }
    }
    const std::uint64_t w_t1 = kshar::hal::monotonic_ns();
    const double w_secs = static_cast<double>(std::max<std::uint64_t>(w_t1 - w_t0, 1U)) * 1.0e-9;
    const double gib_denom = static_cast<double>(1ULL << 30U);
    const double write_gib_s = static_cast<double>(encoded.size()) / (w_secs * gib_denom);

    TraceStreamData decoded{};
    const std::uint64_t r_t0 = kshar::hal::monotonic_ns();
    {
        TraceReader reader;
        if (reader.open_memory(encoded.data(), encoded.size()) == StatusCode::Ok) {
            static_cast<void>(reader.read_all(decoded));
        }
    }
    const std::uint64_t r_t1 = kshar::hal::monotonic_ns();
    const double r_secs = static_cast<double>(std::max<std::uint64_t>(r_t1 - r_t0, 1U)) * 1.0e-9;
    const double read_gib_s = static_cast<double>(encoded.size()) / (r_secs * gib_denom);

    const std::uint64_t crc_t0 = kshar::hal::monotonic_ns();
    const std::uint32_t csum = kshar::telemetry::crc32c(encoded.data(), encoded.size());
    const std::uint64_t crc_t1 = kshar::hal::monotonic_ns();
    kshar::bench::do_not_optimize_sink(csum);
    const double crc_secs =
        static_cast<double>(std::max<std::uint64_t>(crc_t1 - crc_t0, 1U)) * 1.0e-9;
    const double crc_gib_s = static_cast<double>(encoded.size()) / (crc_secs * gib_denom);

    if (opts.json_output) {
        std::printf(
            "{\"trace_bytes\":%zu,\"events\":%zu,\"write_gib_s\":%.4f,"
            "\"read_gib_s\":%.4f,\"crc32c_gib_s\":%.4f}\n",
            encoded.size(), decoded.events.size(), write_gib_s, read_gib_s, crc_gib_s);
    } else {
        std::printf("trace_ksharbin bytes=%zu events=%zu write=%.3f GiB/s "
                    "read=%.3f GiB/s crc32c=%.3f GiB/s\n",
                    encoded.size(), decoded.events.size(), write_gib_s, read_gib_s, crc_gib_s);
    }
}

StatusCode noop_sandbox_fn(void* user_ctx) {
    auto* counter = static_cast<std::uint64_t*>(user_ctx);
    if (counter != nullptr) {
        ++(*counter);
    }
    return StatusCode::Ok;
}

void bench_sandbox_dispatch(const CommonBenchOptions& opts) {
    const std::size_t calls = std::max<std::size_t>(64U, opts.iterations * 8U);
    HdrHistogram hist(HdrHistogramConfig{1U, 60'000'000'000ULL, 3U});
    std::uint64_t counter = 0U;

    for (std::size_t i = 0U; i < calls; ++i) {
        const std::uint64_t t0 = kshar::hal::monotonic_ns();
        const SandboxResult res = kshar::engine::execute_sandboxed(&noop_sandbox_fn, &counter);
        const std::uint64_t t1 = kshar::hal::monotonic_ns();
        if (res.status == StatusCode::Ok) {
            const std::uint64_t ns = std::max<std::uint64_t>(1U, (t1 >= t0) ? (t1 - t0) : 1U);
            static_cast<void>(hist.record(std::min<std::uint64_t>(ns, 60'000'000'000ULL)));
        }
    }
    const HdrSummary summary = hist.summarize();
    const double mean_s = std::max(1.0, summary.mean) * 1.0e-9;
    kshar::bench::print_hdr_metrics_row("sandbox_execute_guarded", summary, 1.0 / mean_s, 0.0,
                                        opts.json_output);
}

} // namespace

int main(int argc, char** argv) {
    CommonBenchOptions opts{};
    if (!kshar::bench::parse_common_flags(
            argc, argv, "Kshar C++20 Latency Jitter and Trace Throughput Suite", opts)) {
        return 1;
    }
    if (opts.help_requested) {
        kshar::bench::print_common_usage(
            (argc > 0) ? argv[0] : nullptr,
            "Kshar C++20 Latency Jitter and Trace Throughput Suite");
        return 0;
    }

    const kshar::hal::TopologyInfo topo = kshar::hal::probe_topology();
    const TimerCalibration cal = kshar::hal::timer_calibration();
    kshar::bench::print_host_banner("bench_hdr_jitter", topo, cal);

    bench_timer_floor_and_rfc3550_jitter(opts, cal);
    bench_hdr_histogram_precision(opts);
    bench_trace_serialization(opts);
    bench_sandbox_dispatch(opts);
    return 0;
}
