// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/telemetry.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using kshar::hal::TimerCalibration;
using kshar::telemetry::EventKind;
using kshar::telemetry::HdrHistogram;
using kshar::telemetry::HdrHistogramConfig;
using kshar::telemetry::HdrSummary;
using kshar::telemetry::MpscRingBuffer;
using kshar::telemetry::SpscRingBuffer;
using kshar::telemetry::TelemetryEvent;

struct BenchConfig {
    std::size_t samples = 100'000U;
    std::size_t warmup = 10'000U;
    std::size_t capacity = 4096U;
    std::uint32_t producers = 4U;
    bool pin_threads = true;
};

[[nodiscard]] bool parse_u64_arg(const char* raw, std::uint64_t& out_val) noexcept {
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

void print_usage(const char* prog) noexcept {
    std::printf(
        "Usage: %s [--samples N] [--warmup N] [--capacity C] [--producers P] [--pin|--no-pin]\n",
        (prog != nullptr) ? prog : "bench_ringbuffer_latency");
}

[[nodiscard]] bool parse_args(int argc, char** argv, BenchConfig& cfg, bool& out_help) noexcept {
    out_help = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            out_help = true;
            return true;
        }
        if (arg == "--pin") {
            cfg.pin_threads = true;
            continue;
        }
        if (arg == "--no-pin") {
            cfg.pin_threads = false;
            continue;
        }
        if (i + 1 >= argc) {
            return false;
        }

        std::uint64_t val = 0U;
        if (!parse_u64_arg(argv[++i], val)) {
            return false;
        }
        if (arg == "--samples" && val > 0U) {
            cfg.samples = static_cast<std::size_t>(val);
        } else if (arg == "--warmup") {
            cfg.warmup = static_cast<std::size_t>(val);
        } else if (arg == "--capacity" && val >= 2U) {
            cfg.capacity = static_cast<std::size_t>(val);
        } else if (arg == "--producers" && val >= 1U) {
            cfg.producers = static_cast<std::uint32_t>(std::min<std::uint64_t>(val, 64ULL));
        } else {
            return false;
        }
    }
    return true;
}

void print_summary_row(std::string_view name, const HdrSummary& sum, double mops_per_sec) noexcept {
    std::printf(
        "bench=%.*s samples=%llu min_ns=%llu p50_ns=%.1f p95_ns=%.1f p99_ns=%.1f p99_9_ns=%.1f "
        "p99_99_ns=%.1f max_ns=%llu mean_ns=%.2f mops_per_sec=%.2f\n",
        static_cast<int>(name.size()), name.data(),
        static_cast<unsigned long long>(sum.total_count),
        static_cast<unsigned long long>(sum.min_value), sum.p50, sum.p95, sum.p99, sum.p99_9,
        sum.p99_99, static_cast<unsigned long long>(sum.max_value), sum.mean, mops_per_sec);
}

void bench_spsc_uncontended(const BenchConfig& cfg, const TimerCalibration& cal,
                            std::uint32_t hw_cores) noexcept {
    if (cfg.pin_threads && hw_cores > 0U) {
        static_cast<void>(kshar::hal::pin_current_thread_to_core(0U));
    }

    SpscRingBuffer rb(cfg.capacity);
    HdrHistogram hist(HdrHistogramConfig{1U, 60'000'000'000ULL, 3U});
    TelemetryEvent out_ev{};

    for (std::size_t i = 0U; i < cfg.warmup; ++i) {
        TelemetryEvent ev{};
        ev.kind = EventKind::LatencySample;
        ev.seq = static_cast<std::uint64_t>(i);
        static_cast<void>(rb.try_push(ev));
        static_cast<void>(rb.try_pop(out_ev));
    }

    const std::uint64_t wall_start = kshar::hal::monotonic_ns();
    for (std::size_t i = 0U; i < cfg.samples; ++i) {
        TelemetryEvent ev{};
        ev.kind = EventKind::LatencySample;
        ev.seq = static_cast<std::uint64_t>(i);
        const std::uint64_t t0 = kshar::hal::read_serialized_ticks_start();
        static_cast<void>(rb.try_push(ev));
        static_cast<void>(rb.try_pop(out_ev));
        const std::uint64_t t1 = kshar::hal::read_serialized_ticks_end();
        const std::uint64_t ns =
            kshar::hal::ticks_to_ns((t1 >= t0) ? (t1 - t0) : 0U, cal);
        static_cast<void>(hist.record(std::min<std::uint64_t>(ns, 60'000'000'000ULL)));
    }
    const std::uint64_t wall_end = kshar::hal::monotonic_ns();
    const double elapsed_s = static_cast<double>(std::max<std::uint64_t>(wall_end - wall_start, 1U)) * 1.0e-9;
    const double mops = (static_cast<double>(cfg.samples) / elapsed_s) * 1.0e-6;
    print_summary_row("spsc_uncontended_push_pop", hist.summarize(), mops);
}

void bench_spsc_ping_pong(const BenchConfig& cfg, const TimerCalibration& cal,
                          std::uint32_t hw_cores) noexcept {
    SpscRingBuffer a_to_b(cfg.capacity);
    SpscRingBuffer b_to_a(cfg.capacity);
    HdrHistogram hist(HdrHistogramConfig{1U, 60'000'000'000ULL, 3U});
    const std::size_t total_iters = cfg.warmup + cfg.samples;

    std::thread pong_thread([&]() {
        if (cfg.pin_threads && hw_cores > 1U) {
            static_cast<void>(kshar::hal::pin_current_thread_to_core(1U % hw_cores));
        }
        TelemetryEvent msg{};
        for (std::size_t i = 0U; i < total_iters; ++i) {
            while (!a_to_b.try_pop(msg)) {
                std::this_thread::yield();
            }
            while (!b_to_a.try_push(msg)) {
                std::this_thread::yield();
            }
        }
    });

    if (cfg.pin_threads && hw_cores > 0U) {
        static_cast<void>(kshar::hal::pin_current_thread_to_core(0U));
    }

    TelemetryEvent reply{};
    std::uint64_t wall_start = kshar::hal::monotonic_ns();
    for (std::size_t i = 0U; i < total_iters; ++i) {
        if (i == cfg.warmup) {
            wall_start = kshar::hal::monotonic_ns();
        }
        TelemetryEvent msg{};
        msg.kind = EventKind::LatencySample;
        msg.seq = static_cast<std::uint64_t>(i);
        const std::uint64_t t0 = kshar::hal::read_serialized_ticks_start();
        while (!a_to_b.try_push(msg)) {
            std::this_thread::yield();
        }
        while (!b_to_a.try_pop(reply)) {
            std::this_thread::yield();
        }
        const std::uint64_t t1 = kshar::hal::read_serialized_ticks_end();
        if (i >= cfg.warmup) {
            const std::uint64_t rtt_ns =
                kshar::hal::ticks_to_ns((t1 >= t0) ? (t1 - t0) : 0U, cal);
            const std::uint64_t one_way_ns = rtt_ns / 2U;
            static_cast<void>(hist.record(std::min<std::uint64_t>(one_way_ns, 60'000'000'000ULL)));
        }
    }
    const std::uint64_t wall_end = kshar::hal::monotonic_ns();
    pong_thread.join();

    const double elapsed_s = static_cast<double>(std::max<std::uint64_t>(wall_end - wall_start, 1U)) * 1.0e-9;
    const double mops = (static_cast<double>(cfg.samples * 2U) / elapsed_s) * 1.0e-6;
    print_summary_row("spsc_ping_pong_one_way", hist.summarize(), mops);
}

void bench_mpsc_contended(const BenchConfig& cfg, std::uint32_t hw_cores) noexcept {
    const std::uint32_t num_producers = std::max<std::uint32_t>(cfg.producers, 1U);
    const std::size_t per_producer = std::max<std::size_t>(cfg.samples / num_producers, 1U);
    const std::size_t total_events = per_producer * static_cast<std::size_t>(num_producers);

    MpscRingBuffer rb(cfg.capacity);
    std::atomic<std::uint32_t> ready_count{0U};
    std::atomic<bool> start_go{false};
    std::atomic<std::uint32_t> producers_done{0U};

    std::vector<std::thread> producers;
    producers.reserve(num_producers);
    for (std::uint32_t pid = 0U; pid < num_producers; ++pid) {
        producers.emplace_back([&, pid]() {
            if (cfg.pin_threads && hw_cores > 0U) {
                static_cast<void>(
                    kshar::hal::pin_current_thread_to_core((pid + 1U) % hw_cores));
            }
            ready_count.fetch_add(1U, std::memory_order_acq_rel);
            while (!start_go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            for (std::size_t seq = 0U; seq < per_producer; ++seq) {
                TelemetryEvent ev{};
                ev.kind = EventKind::StressSample;
                ev.worker_id = pid;
                ev.seq = static_cast<std::uint64_t>(seq);
                while (!rb.try_push(ev)) {
                    std::this_thread::yield();
                }
            }
            producers_done.fetch_add(1U, std::memory_order_release);
        });
    }

    if (cfg.pin_threads && hw_cores > 0U) {
        static_cast<void>(kshar::hal::pin_current_thread_to_core(0U));
    }

    while (ready_count.load(std::memory_order_acquire) < num_producers) {
        std::this_thread::yield();
    }

    const std::uint64_t wall_start = kshar::hal::monotonic_ns();
    start_go.store(true, std::memory_order_release);

    std::size_t consumed = 0U;
    TelemetryEvent scratch[64]{};
    while (consumed < total_events) {
        const std::size_t n = rb.try_pop_batch(scratch, 64U);
        if (n > 0U) {
            consumed += n;
        } else if (producers_done.load(std::memory_order_acquire) == num_producers && rb.empty()) {
            break;
        } else {
            std::this_thread::yield();
        }
    }
    const std::uint64_t wall_end = kshar::hal::monotonic_ns();

    for (std::thread& t : producers) {
        t.join();
    }

    const double elapsed_s = static_cast<double>(std::max<std::uint64_t>(wall_end - wall_start, 1U)) * 1.0e-9;
    const double mops = (static_cast<double>(consumed) / elapsed_s) * 1.0e-6;
    std::printf("bench=mpsc_contended_throughput producers=%u consumed=%zu dropped=%llu "
                "elapsed_ms=%.3f mops_per_sec=%.2f\n",
                num_producers, consumed, static_cast<unsigned long long>(rb.dropped_count()),
                elapsed_s * 1000.0, mops);
}

} // namespace

int main(int argc, char** argv) {
    BenchConfig cfg{};
    bool show_help = false;
    if (!parse_args(argc, argv, cfg, show_help)) {
        print_usage((argc > 0) ? argv[0] : nullptr);
        return 1;
    }
    if (show_help) {
        print_usage((argc > 0) ? argv[0] : nullptr);
        return 0;
    }

    const TimerCalibration cal = kshar::hal::timer_calibration();
    const std::uint32_t hw_cores = kshar::hal::hardware_concurrency_clamped();

    std::printf("kshar_telemetry_bench clock=%s ticks_per_sec=%llu cores=%u capacity=%zu "
                "samples=%zu warmup=%zu\n",
                kshar::hal::clock_source_name(cal.source),
                static_cast<unsigned long long>(cal.ticks_per_sec), hw_cores, cfg.capacity,
                cfg.samples, cfg.warmup);

    bench_spsc_uncontended(cfg, cal, hw_cores);
    bench_spsc_ping_pong(cfg, cal, hw_cores);
    bench_mpsc_contended(cfg, hw_cores);
    return 0;
}
