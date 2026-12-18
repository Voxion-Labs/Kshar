// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/watchdog.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace kshar::engine {

namespace {

[[nodiscard]] std::uint32_t resolve_worker_count(std::uint32_t requested) noexcept {
    return (requested == 0U) ? hal::hardware_concurrency_clamped() : requested;
}

void run_shard_entry(SchedulerConfig config, std::uint32_t worker_id, std::uint64_t item_begin,
                     std::uint64_t item_end, std::uint32_t op_id, ShardedTaskFn fn, void* user_ctx,
                     const Watchdog* watchdog, std::uint32_t hw_cores, StatusCode* out_status) {
    if (config.pin_threads && hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % hw_cores));
    }
    DeterministicRng rng(SeedKey{config.campaign_seed, config.run_id, worker_id, op_id});
    *out_status = fn(worker_id, item_begin, item_end, rng, watchdog, user_ctx);
}

} // namespace

DeterministicScheduler::DeterministicScheduler(SchedulerConfig config)
    : config_(config), resolved_workers_(resolve_worker_count(config.num_workers)) {}

DeterministicScheduler::~DeterministicScheduler() = default;

std::uint32_t DeterministicScheduler::worker_count() const noexcept {
    return resolved_workers_;
}

StatusCode DeterministicScheduler::parallel_for_shards(std::uint64_t total_items,
                                                       std::uint32_t op_id, ShardedTaskFn fn,
                                                       void* user_ctx, Watchdog* watchdog) {
    if (fn == nullptr) {
        return StatusCode::InvalidArgument;
    }
    if (watchdog != nullptr && watchdog->should_abort()) {
        return watchdog->abort_reason();
    }
    if (total_items == 0U) {
        return StatusCode::Ok;
    }

    const std::uint32_t active_workers = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(total_items, static_cast<std::uint64_t>(resolved_workers_)));

    if (active_workers == 1U && !config_.pin_threads) {
        DeterministicRng rng(SeedKey{config_.campaign_seed, config_.run_id, 0U, op_id});
        return fn(0U, 0U, total_items, rng, watchdog, user_ctx);
    }

    const std::uint64_t base_chunk = total_items / active_workers;
    const std::uint64_t remainder = total_items % active_workers;
    const std::uint32_t hw_cores = hal::hardware_concurrency_clamped();

    std::vector<StatusCode> statuses(active_workers, StatusCode::Ok);
    std::vector<std::thread> workers;
    workers.reserve(active_workers);

    std::atomic<bool> spawn_failed{false};

    for (std::uint32_t wid = 0U; wid < active_workers; ++wid) {
        const std::uint64_t wid64 = static_cast<std::uint64_t>(wid);
        const std::uint64_t item_begin =
            (wid64 * base_chunk) + std::min<std::uint64_t>(wid64, remainder);
        const std::uint64_t item_count = base_chunk + ((wid64 < remainder) ? 1ULL : 0ULL);
        const std::uint64_t item_end = item_begin + item_count;

        try {
            workers.emplace_back(&run_shard_entry, config_, wid, item_begin, item_end, op_id, fn,
                                 user_ctx, watchdog, hw_cores, &statuses[wid]);
        } catch (...) {
            spawn_failed.store(true, std::memory_order_release);
            break;
        }
    }

    for (std::thread& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }

    if (spawn_failed.load(std::memory_order_acquire)) {
        return StatusCode::InternalError;
    }

    for (const StatusCode rc : statuses) {
        if (rc != StatusCode::Ok) {
            return rc;
        }
    }

    if (watchdog != nullptr && watchdog->should_abort()) {
        return watchdog->abort_reason();
    }

    return StatusCode::Ok;
}

} // namespace kshar::engine
