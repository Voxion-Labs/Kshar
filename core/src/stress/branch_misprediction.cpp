// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::uint64_t kBatchSize = 64ULL;

struct alignas(kCacheLineBytes) BranchWorkerMetrics {
    std::uint64_t ops = 0U;
    std::uint64_t digest = 0U;
};

[[nodiscard]] std::uint64_t mix_step(std::uint64_t v) noexcept {
    v ^= (v >> 30U);
    v *= 0xBF58476D1CE4E5B9ULL;
    v ^= (v >> 27U);
    return v;
}

void branch_worker(const std::vector<std::uint64_t>* table, BranchWorkerMetrics* metrics,
                   std::uint32_t worker_id, std::uint32_t hw_cores, bool pin_threads,
                   std::uint64_t deadline_ns, std::uint64_t max_iters_per_thread,
                   std::uint64_t seed, engine::Watchdog* watchdog,
                   std::atomic<std::uint64_t>* start_barrier, std::uint32_t total_threads,
                   const std::atomic<bool>* cancel_flag) {
    if (pin_threads && hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % hw_cores));
    }

    if (!wait_stress_barrier(*start_barrier, total_threads, *cancel_flag, watchdog)) {
        return;
    }

    const std::size_t n = table->size();
    const std::uint64_t* raw_table = table->data();
    std::size_t idx = (static_cast<std::size_t>(worker_id) * 131U) % n;

    std::uint64_t state_taken = seed ^ static_cast<std::uint64_t>(worker_id);
    std::uint64_t state_untaken = seed + 0x9E3779B97F4A7C15ULL + static_cast<std::uint64_t>(worker_id);
    std::uint64_t ops = 0U;

    while (true) {
        if (cancel_flag->load(std::memory_order_acquire) ||
            (watchdog != nullptr && watchdog->should_abort())) {
            break;
        }
        if (max_iters_per_thread > 0U && ops >= max_iters_per_thread) {
            break;
        }
        if (deadline_ns > 0U && hal::monotonic_ns() >= deadline_ns) {
            break;
        }

        const std::uint64_t batch = (max_iters_per_thread > 0U)
                                        ? std::min(kBatchSize, max_iters_per_thread - ops)
                                        : kBatchSize;
        for (std::uint64_t step = 0U; step < batch; ++step) {
            const std::uint64_t entry = raw_table[idx];
            if ((entry & 1ULL) != 0ULL) {
                state_taken = mix_step(state_taken ^ entry);
                idx = (idx + 1U + static_cast<std::size_t>(state_taken & 7U)) % n;
            } else {
                state_untaken = mix_step(state_untaken + entry + (state_taken >> 5U));
                idx = (idx + 3U + static_cast<std::size_t>(state_untaken & 7U)) % n;
            }
        }
        ops += batch;
    }

    metrics->ops = ops;
    metrics->digest = state_taken ^ state_untaken;
}

} // namespace

StatusCode run_branch_misprediction(const BranchMispredictionSpec& spec, StressResult& out_result,
                                    engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::BranchMisprediction;

    if ((spec.common.duration_ms == 0U && spec.common.max_iterations == 0U) ||
        spec.table_len == 0U || !std::isfinite(spec.taken_probability) ||
        spec.taken_probability < 0.0 || spec.taken_probability > 1.0) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }
    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.status = watchdog->abort_reason();
        out_result.aborted_by_watchdog = true;
        return out_result.status;
    }

    const std::size_t table_len = static_cast<std::size_t>(spec.table_len);
    std::vector<std::uint64_t> table(table_len);
    DeterministicRng rng(
        SeedKey{spec.common.seed, 0ULL, 0U, static_cast<std::uint32_t>(StressKind::BranchMisprediction)});
    for (std::size_t i = 0U; i < table_len; ++i) {
        const std::uint64_t payload = rng.next_u64() & ~1ULL;
        const std::uint64_t taken_bit = rng.bernoulli(spec.taken_probability) ? 1ULL : 0ULL;
        table[i] = payload | taken_bit;
    }

    const std::uint32_t hw_cores = hal::hardware_concurrency_clamped();
    const std::uint32_t num_workers =
        (spec.common.threads == 0U) ? hw_cores : std::max<std::uint32_t>(spec.common.threads, 1U);
    out_result.threads_used = num_workers;

    const std::uint64_t per_thread_iters =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    std::vector<BranchWorkerMetrics> metrics(num_workers);
    std::atomic<std::uint64_t> start_barrier{0U};
    std::atomic<bool> cancel_flag{false};
    std::vector<std::thread> workers;
    workers.reserve(num_workers);

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t deadline_ns =
        (spec.common.duration_ms > 0U) ? (start_ns + (spec.common.duration_ms * kNsPerMs)) : 0U;

    bool spawn_failed = false;
    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        try {
            workers.emplace_back(&branch_worker, &table, &metrics[wid], wid, hw_cores,
                                 spec.common.pin_threads, deadline_ns, per_thread_iters,
                                 spec.common.seed, watchdog, &start_barrier, num_workers,
                                 &cancel_flag);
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
    for (const BranchWorkerMetrics& wm : metrics) {
        total_ops += wm.ops;
        checksum ^= wm.digest;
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
