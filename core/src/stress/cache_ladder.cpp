// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;

struct AlignedArenaDeleter {
    void operator()(void* ptr) const noexcept {
        hal::aligned_free_bytes(ptr);
    }
};

struct alignas(kCacheLineBytes) ChaseWorkerMetrics {
    std::uint64_t hops = 0U;
    std::uint64_t end_index = 0U;
};

// Build a single Hamiltonian cycle of length num_nodes via Sattolo's algorithm so every
// cache line in the working set is visited once before repeating, defeating prefetchers.
void build_sattolo_cycle(std::uint64_t* arena, std::size_t num_nodes, std::size_t slot_stride_u64,
                         DeterministicRng& rng) {
    std::vector<std::size_t> order(num_nodes);
    for (std::size_t i = 0U; i < num_nodes; ++i) {
        order[i] = i;
    }

    for (std::size_t i = num_nodes - 1U; i > 0U; --i) {
        const std::size_t j = static_cast<std::size_t>(rng.uniform_index(static_cast<std::uint64_t>(i)));
        std::swap(order[i], order[j]);
    }

    for (std::size_t i = 0U; i < num_nodes; ++i) {
        const std::size_t next_slot = order[i] * slot_stride_u64;
        arena[i * slot_stride_u64] = static_cast<std::uint64_t>(next_slot);
    }
}

void cache_ladder_worker(const std::uint64_t* arena, std::size_t start_node,
                         std::size_t slot_stride_u64, std::uint32_t hops_per_batch,
                         ChaseWorkerMetrics* metrics, std::uint32_t worker_id,
                         std::uint32_t hw_cores, bool pin_threads, std::uint64_t deadline_ns,
                         std::uint64_t max_hops_per_thread, engine::Watchdog* watchdog,
                         std::atomic<std::uint64_t>* start_barrier, std::uint32_t total_threads,
                         const std::atomic<bool>* cancel_flag) {
    if (pin_threads && hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % hw_cores));
    }

    if (!wait_stress_barrier(*start_barrier, total_threads, *cancel_flag, watchdog)) {
        return;
    }

    std::uint64_t cur = static_cast<std::uint64_t>(start_node * slot_stride_u64);
    std::uint64_t total_hops = 0U;
    const std::uint64_t batch_limit = static_cast<std::uint64_t>(hops_per_batch);

    while (true) {
        if (cancel_flag->load(std::memory_order_acquire) ||
            (watchdog != nullptr && watchdog->should_abort())) {
            break;
        }
        if (max_hops_per_thread > 0U && total_hops >= max_hops_per_thread) {
            break;
        }
        if (deadline_ns > 0U && hal::monotonic_ns() >= deadline_ns) {
            break;
        }

        const std::uint64_t batch =
            (max_hops_per_thread > 0U)
                ? std::min<std::uint64_t>(batch_limit, max_hops_per_thread - total_hops)
                : batch_limit;

        for (std::uint64_t step = 0U; step < batch; ++step) {
            cur = arena[cur];
        }
        total_hops += batch;
    }

    metrics->hops = total_hops;
    metrics->end_index = cur;
}

} // namespace

StatusCode run_cache_ladder(const CacheLadderSpec& spec, StressResult& out_result,
                            engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::CacheLadder;

    if ((spec.common.duration_ms == 0U && spec.common.max_iterations == 0U) ||
        spec.stride_bytes < sizeof(std::uint64_t) || spec.working_set_bytes < spec.stride_bytes ||
        spec.hops_per_batch == 0U) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }
    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.status = watchdog->abort_reason();
        out_result.aborted_by_watchdog = true;
        return out_result.status;
    }

    const std::size_t slot_stride_u64 =
        std::max<std::size_t>(1U, (static_cast<std::size_t>(spec.stride_bytes) + 7U) / 8U);
    const std::size_t node_bytes = slot_stride_u64 * sizeof(std::uint64_t);
    const std::uint64_t num_nodes_u64 = spec.working_set_bytes / static_cast<std::uint64_t>(node_bytes);
    if (num_nodes_u64 < 2U) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }
    if (num_nodes_u64 > std::numeric_limits<std::size_t>::max() / node_bytes) {
        out_result.status = StatusCode::MemoryLimitExceeded;
        return StatusCode::MemoryLimitExceeded;
    }

    const std::size_t num_nodes = static_cast<std::size_t>(num_nodes_u64);
    const std::size_t arena_bytes = num_nodes * node_bytes;

    std::unique_ptr<void, AlignedArenaDeleter> arena_guard(
        hal::aligned_alloc_bytes(kCacheLineBytes, arena_bytes));
    if (!arena_guard) {
        out_result.status = StatusCode::MemoryLimitExceeded;
        return StatusCode::MemoryLimitExceeded;
    }

    auto* arena = static_cast<std::uint64_t*>(arena_guard.get());
    std::fill_n(arena, num_nodes * slot_stride_u64, 0ULL);

    DeterministicRng rng(SeedKey{spec.common.seed, 0ULL, 0U, static_cast<std::uint32_t>(StressKind::CacheLadder)});
    build_sattolo_cycle(arena, num_nodes, slot_stride_u64, rng);

    const std::uint32_t hw_cores = hal::hardware_concurrency_clamped();
    const std::uint32_t num_workers =
        (spec.common.threads == 0U) ? hw_cores : std::max<std::uint32_t>(spec.common.threads, 1U);
    out_result.threads_used = num_workers;

    const std::uint64_t per_thread_hops =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    std::vector<ChaseWorkerMetrics> metrics(num_workers);
    std::atomic<std::uint64_t> start_barrier{0U};
    std::atomic<bool> cancel_flag{false};
    std::vector<std::thread> workers;
    workers.reserve(num_workers);

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t deadline_ns =
        (spec.common.duration_ms > 0U) ? (start_ns + (spec.common.duration_ms * kNsPerMs)) : 0U;

    bool spawn_failed = false;
    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        const std::size_t start_node =
            ((static_cast<std::size_t>(wid) * num_nodes) / num_workers) % num_nodes;
        try {
            workers.emplace_back(&cache_ladder_worker, arena, start_node, slot_stride_u64,
                                 spec.hops_per_batch, &metrics[wid], wid, hw_cores,
                                 spec.common.pin_threads, deadline_ns, per_thread_hops, watchdog,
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

    std::uint64_t total_hops = 0U;
    std::uint64_t checksum = 0U;
    for (const ChaseWorkerMetrics& wm : metrics) {
        total_hops += wm.hops;
        checksum ^= wm.end_index;
    }

    out_result.total_ops = total_hops;
    out_result.bytes_touched = total_hops * static_cast<std::uint64_t>(spec.stride_bytes);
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
