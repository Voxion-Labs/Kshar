// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::uint32_t kPatternTriad = 0U;
constexpr std::uint32_t kPatternCopy = 1U;
constexpr std::uint32_t kPatternRead = 2U;
constexpr std::uint32_t kPatternWrite = 3U;
constexpr std::size_t kDoublesPerLine = kCacheLineBytes / sizeof(double);
constexpr double kTriadAlpha = 0.375;

struct AlignedArenaDeleter {
    void operator()(void* ptr) const noexcept {
        hal::aligned_free_bytes(ptr);
    }
};

struct alignas(kCacheLineBytes) BandwidthWorkerMetrics {
    std::uint64_t ops = 0U;
    std::uint64_t digest = 0U;
};

struct BandwidthWorkerContext {
    std::size_t elems_per_array = 0U;
    std::size_t padded_stride_elems = 0U;
    std::size_t num_arrays = 1U;
    std::uint32_t pattern = kPatternTriad;
    std::uint32_t hw_cores = 1U;
    bool pin_threads = true;
    std::uint64_t deadline_ns = 0U;
    std::uint64_t max_iters_per_thread = 0U;
    std::uint32_t total_threads = 1U;
    engine::Watchdog* watchdog = nullptr;
    std::atomic<std::uint64_t>* start_barrier = nullptr;
    const std::atomic<bool>* cancel_flag = nullptr;
    std::atomic<bool>* alloc_failed = nullptr;
};

[[nodiscard]] std::size_t streams_for_pattern(std::uint32_t pattern) noexcept {
    switch (pattern) {
    case kPatternTriad:
        return 3U;
    case kPatternCopy:
        return 2U;
    case kPatternRead:
    case kPatternWrite:
        return 1U;
    default:
        return 0U;
    }
}

[[nodiscard]] double run_triad_pass(double* dst, const double* src_b, const double* src_c,
                                    std::size_t len, double phase) noexcept {
    for (std::size_t i = 0U; i < len; ++i) {
        dst[i] = (src_b[i] * phase) + (kTriadAlpha * src_c[i]);
    }
    return dst[len - 1U];
}

[[nodiscard]] double run_copy_pass(double* dst, const double* src, std::size_t len,
                                   double phase_eps) noexcept {
    for (std::size_t i = 0U; i < len; ++i) {
        dst[i] = src[i] + phase_eps;
    }
    return dst[len - 1U];
}

[[nodiscard]] double run_read_pass(const double* src, std::size_t len) noexcept {
    double acc0 = 0.0;
    double acc1 = 0.0;
    double acc2 = 0.0;
    double acc3 = 0.0;

    std::size_t i = 0U;
    for (; i + 4U <= len; i += 4U) {
        acc0 += src[i];
        acc1 += src[i + 1U];
        acc2 += src[i + 2U];
        acc3 += src[i + 3U];
    }
    for (; i < len; ++i) {
        acc0 += src[i];
    }
    return (acc0 + acc1) + (acc2 + acc3);
}

[[nodiscard]] double run_write_pass(double* dst, std::size_t len, double base_val) noexcept {
    for (std::size_t i = 0U; i < len; ++i) {
        dst[i] = base_val + (static_cast<double>(i & 63U) * 0.00390625);
    }
    return dst[len - 1U];
}

void bandwidth_worker(const BandwidthWorkerContext* ctx, std::uint32_t worker_id,
                      BandwidthWorkerMetrics* metrics) {
    if (ctx->pin_threads && ctx->hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % ctx->hw_cores));
    }

    const std::size_t total_elems = ctx->num_arrays * ctx->padded_stride_elems;
    const std::size_t total_bytes = total_elems * sizeof(double);

    // Allocate inside the pinned worker so OS first-touch backs buffers on the local NUMA node.
    std::unique_ptr<void, AlignedArenaDeleter> arena(
        hal::aligned_alloc_bytes(kCacheLineBytes, total_bytes));
    if (!arena) {
        ctx->alloc_failed->store(true, std::memory_order_release);
        static_cast<void>(wait_stress_barrier(*ctx->start_barrier, ctx->total_threads,
                                              *ctx->cancel_flag, ctx->watchdog));
        return;
    }

    auto* base = static_cast<double*>(arena.get());
    for (std::size_t i = 0U; i < total_elems; ++i) {
        base[i] = 0.5 + (static_cast<double>((i + worker_id) & 63U) * 0.015625);
    }

    if (!wait_stress_barrier(*ctx->start_barrier, ctx->total_threads, *ctx->cancel_flag,
                             ctx->watchdog)) {
        return;
    }
    if (ctx->alloc_failed->load(std::memory_order_acquire)) {
        return;
    }

    double* arr_a = base;
    double* arr_b = (ctx->num_arrays >= 2U) ? (base + ctx->padded_stride_elems) : base;
    double* arr_c = (ctx->num_arrays >= 3U) ? (base + (2U * ctx->padded_stride_elems)) : base;

    std::uint64_t ops = 0U;
    std::uint64_t pass = 0U;
    double sink = 0.0;
    const std::uint64_t elems_u64 = static_cast<std::uint64_t>(ctx->elems_per_array);

    while (true) {
        if (ctx->cancel_flag->load(std::memory_order_acquire) ||
            (ctx->watchdog != nullptr && ctx->watchdog->should_abort())) {
            break;
        }
        if (ctx->max_iters_per_thread > 0U && ops >= ctx->max_iters_per_thread) {
            break;
        }
        if (ctx->deadline_ns > 0U && hal::monotonic_ns() >= ctx->deadline_ns) {
            break;
        }

        const double phase = 0.9375 + (static_cast<double>(pass & 15U) * 0.00390625);
        switch (ctx->pattern) {
        case kPatternTriad:
            sink = run_triad_pass(arr_a, arr_b, arr_c, ctx->elems_per_array, phase);
            break;
        case kPatternCopy:
            sink = run_copy_pass(arr_a, arr_b, ctx->elems_per_array, phase * 0.0625);
            break;
        case kPatternRead:
            sink = run_read_pass(arr_a, ctx->elems_per_array);
            break;
        case kPatternWrite:
        default:
            sink = run_write_pass(arr_a, ctx->elems_per_array, phase);
            break;
        }

        ops += elems_u64;
        ++pass;
    }

    metrics->ops = ops;
    metrics->digest = std::bit_cast<std::uint64_t>(sink) ^
                      std::bit_cast<std::uint64_t>(arr_a[ctx->elems_per_array - 1U]);
}

} // namespace

StatusCode run_memory_bandwidth(const MemoryBandwidthSpec& spec, StressResult& out_result,
                                engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::MemoryBandwidth;

    const std::size_t num_arrays = streams_for_pattern(spec.pattern);
    if ((spec.common.duration_ms == 0U && spec.common.max_iterations == 0U) ||
        num_arrays == 0U) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    const std::uint64_t min_bytes = static_cast<std::uint64_t>(num_arrays) * kCacheLineBytes;
    if (spec.buffer_bytes_per_thread < min_bytes) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.aborted_by_watchdog = true;
        out_result.status = watchdog->abort_reason();
        return out_result.status;
    }

    const std::uint64_t raw_bytes_per_array = spec.buffer_bytes_per_thread / num_arrays;
    const std::uint64_t aligned_bytes_per_array =
        (raw_bytes_per_array / kCacheLineBytes) * kCacheLineBytes;
    if (aligned_bytes_per_array < kCacheLineBytes ||
        aligned_bytes_per_array > std::numeric_limits<std::size_t>::max() / num_arrays) {
        out_result.status = StatusCode::MemoryLimitExceeded;
        return StatusCode::MemoryLimitExceeded;
    }

    const auto elems_per_array = static_cast<std::size_t>(aligned_bytes_per_array / sizeof(double));
    const std::size_t padded_stride_elems =
        ((elems_per_array + kDoublesPerLine - 1U) / kDoublesPerLine) * kDoublesPerLine;

    const std::uint32_t hw_cores = hal::hardware_concurrency_clamped();
    const std::uint32_t num_workers =
        (spec.common.threads == 0U) ? hw_cores : std::max<std::uint32_t>(spec.common.threads, 1U);
    out_result.threads_used = num_workers;

    const std::uint64_t per_thread_iters =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    std::vector<BandwidthWorkerMetrics> metrics(num_workers);
    std::atomic<std::uint64_t> start_barrier{0U};
    std::atomic<bool> cancel_flag{false};
    std::atomic<bool> alloc_failed{false};

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t deadline_ns =
        (spec.common.duration_ms > 0U) ? (start_ns + (spec.common.duration_ms * kNsPerMs)) : 0U;

    const BandwidthWorkerContext ctx{
        .elems_per_array = elems_per_array,
        .padded_stride_elems = padded_stride_elems,
        .num_arrays = num_arrays,
        .pattern = spec.pattern,
        .hw_cores = hw_cores,
        .pin_threads = spec.common.pin_threads,
        .deadline_ns = deadline_ns,
        .max_iters_per_thread = per_thread_iters,
        .total_threads = num_workers,
        .watchdog = watchdog,
        .start_barrier = &start_barrier,
        .cancel_flag = &cancel_flag,
        .alloc_failed = &alloc_failed,
    };

    std::vector<std::thread> workers;
    workers.reserve(num_workers);
    bool spawn_failed = false;
    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        try {
            workers.emplace_back(&bandwidth_worker, &ctx, wid, &metrics[wid]);
        } catch (...) {
            spawn_failed = true;
            cancel_flag.store(true, std::memory_order_release);
            start_barrier.store(num_workers, std::memory_order_release);
            break;
        }
    }

    for (std::thread& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }

    if (spawn_failed) {
        out_result.status = StatusCode::InternalError;
        return StatusCode::InternalError;
    }
    if (alloc_failed.load(std::memory_order_acquire)) {
        out_result.status = StatusCode::MemoryLimitExceeded;
        return StatusCode::MemoryLimitExceeded;
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    const std::uint64_t elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;

    std::uint64_t total_ops = 0U;
    std::uint64_t checksum = 0U;
    for (const BandwidthWorkerMetrics& wm : metrics) {
        total_ops += wm.ops;
        checksum ^= wm.digest;
    }

    out_result.total_ops = total_ops;
    out_result.bytes_touched =
        total_ops * static_cast<std::uint64_t>(num_arrays) * sizeof(double);
    out_result.checksum = checksum;
    finalize_stress_metrics(out_result, elapsed_ns);

    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.aborted_by_watchdog = true;
        out_result.status = watchdog->abort_reason();
        return out_result.status;
    }

    out_result.status = StatusCode::Ok;
    return StatusCode::Ok;
}

} // namespace kshar::stress
