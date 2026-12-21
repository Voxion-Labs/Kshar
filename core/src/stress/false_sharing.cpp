// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::uint64_t kBatchSize = 64ULL;

void false_sharing_worker(std::atomic<std::uint64_t>* counter, std::uint32_t worker_id,
                          std::uint32_t hw_cores, bool pin_threads, std::uint64_t deadline_ns,
                          std::uint64_t max_iters_per_thread, engine::Watchdog* watchdog,
                          std::atomic<std::uint64_t>* start_barrier, std::uint32_t total_threads,
                          const std::atomic<bool>* cancel_flag) {
    if (pin_threads && hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % hw_cores));
    }

    start_barrier->fetch_add(1U, std::memory_order_acq_rel);
    while (start_barrier->load(std::memory_order_acquire) < total_threads) {
        if (cancel_flag->load(std::memory_order_acquire) ||
            (watchdog != nullptr && watchdog->should_abort())) {
            return;
        }
        std::this_thread::yield();
    }

    std::uint64_t iters = 0U;
    while (true) {
        if (cancel_flag->load(std::memory_order_acquire) ||
            (watchdog != nullptr && watchdog->should_abort())) {
            break;
        }
        if (max_iters_per_thread > 0U && iters >= max_iters_per_thread) {
            break;
        }
        if (deadline_ns > 0U && hal::monotonic_ns() >= deadline_ns) {
            break;
        }

        const std::uint64_t batch = (max_iters_per_thread > 0U)
                                        ? std::min(kBatchSize, max_iters_per_thread - iters)
                                        : kBatchSize;
        for (std::uint64_t step = 0U; step < batch; ++step) {
            counter->fetch_add(1ULL, std::memory_order_relaxed);
        }
        iters += batch;
    }
}

} // namespace

StatusCode run_false_sharing(const FalseSharingSpec& spec, StressResult& out_result,
                             engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::FalseSharing;

    if (spec.common.duration_ms == 0U && spec.common.max_iterations == 0U) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }
    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.status = watchdog->abort_reason();
        out_result.aborted_by_watchdog = true;
        return out_result.status;
    }

    const std::uint32_t hw_cores = hal::hardware_concurrency_clamped();
    const std::uint32_t num_workers =
        (spec.common.threads == 0U) ? hw_cores : std::max<std::uint32_t>(spec.common.threads, 1U);
    out_result.threads_used = num_workers;

    const std::size_t requested_step =
        std::max<std::size_t>(1U, (static_cast<std::size_t>(spec.stride_bytes) + 7U) / 8U);
    const std::size_t padded_step = kCacheLineBytes / sizeof(std::uint64_t);
    const std::size_t slot_stride_u64 =
        spec.padded_baseline ? std::max(padded_step, requested_step) : requested_step;

    // Offset base by one cache line so slot 0 avoids allocator header metadata neighbors.
    const std::size_t lead_slots = padded_step;
    const std::size_t total_slots = lead_slots + (static_cast<std::size_t>(num_workers) * slot_stride_u64);
    auto slots = std::make_unique<std::atomic<std::uint64_t>[]>(total_slots);
    for (std::size_t i = 0U; i < total_slots; ++i) {
        slots[i].store(0ULL, std::memory_order_relaxed);
    }

    const std::uint64_t per_thread_iters =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t deadline_ns =
        (spec.common.duration_ms > 0U) ? (start_ns + (spec.common.duration_ms * kNsPerMs)) : 0U;

    std::atomic<std::uint64_t> start_barrier{0U};
    std::atomic<bool> cancel_flag{false};
    std::vector<std::thread> workers;
    workers.reserve(num_workers);
    bool spawn_failed = false;

    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        std::atomic<std::uint64_t>* counter =
            &slots[lead_slots + (static_cast<std::size_t>(wid) * slot_stride_u64)];
        try {
            workers.emplace_back(&false_sharing_worker, counter, wid, hw_cores,
                                 spec.common.pin_threads, deadline_ns, per_thread_iters, watchdog,
                                 &start_barrier, num_workers, &cancel_flag);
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

    const std::uint64_t end_ns = hal::monotonic_ns();
    const std::uint64_t elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;

    std::uint64_t total_ops = 0U;
    std::uint64_t checksum = 0U;
    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        const std::uint64_t val =
            slots[lead_slots + (static_cast<std::size_t>(wid) * slot_stride_u64)].load(
                std::memory_order_acquire);
        total_ops += val;
        checksum ^= (val + static_cast<std::uint64_t>(wid));
    }

    out_result.total_ops = total_ops;
    out_result.bytes_touched = total_ops * sizeof(std::uint64_t);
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
