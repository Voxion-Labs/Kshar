// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::uint64_t kCheckInterval = 16ULL;
constexpr std::uint32_t kSpinYieldThreshold = 32U;

[[nodiscard]] std::uint64_t splitmix_work(std::uint64_t acc, std::uint32_t work_iters) noexcept {
    std::uint64_t z = acc + 0x9E3779B97F4A7C15ULL;
    for (std::uint32_t i = 0U; i < work_iters; ++i) {
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        z ^= (z >> 31U);
    }
    return z;
}

class alignas(kCacheLineBytes) TtasSpinLock {
public:
    void lock() noexcept {
        std::uint32_t spins = 0U;
        while (true) {
            if (!flag_.exchange(true, std::memory_order_acquire)) {
                return;
            }
            while (flag_.load(std::memory_order_relaxed)) {
                ++spins;
                if ((spins & (kSpinYieldThreshold - 1U)) == 0U) {
                    std::this_thread::yield();
                }
            }
        }
    }

    void unlock() noexcept {
        flag_.store(false, std::memory_order_release);
    }

private:
    std::atomic<bool> flag_{false};
};

struct alignas(kCacheLineBytes) SharedContentionState {
    std::mutex std_mtx;
    TtasSpinLock spinlock;
    std::uint64_t guarded_val = 0U;
    std::atomic<std::uint64_t> cas_val{0U};
};

struct alignas(kCacheLineBytes) WorkerMetrics {
    std::uint64_t ops = 0U;
    std::uint64_t local_digest = 0U;
};

void contention_worker(const LockContentionSpec* spec, SharedContentionState* shared,
                       WorkerMetrics* metrics, std::uint32_t worker_id, std::uint32_t hw_cores,
                       std::uint64_t deadline_ns, std::uint64_t max_iters_per_thread,
                       engine::Watchdog* watchdog, std::atomic<std::uint64_t>* start_barrier,
                       std::uint32_t total_threads, const std::atomic<bool>* cancel_flag) {
    if (spec->common.pin_threads && hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % hw_cores));
    }

    if (!wait_stress_barrier(*start_barrier, total_threads, *cancel_flag, watchdog)) {
        return;
    }

    std::uint64_t ops = 0U;
    std::uint64_t digest = spec->common.seed ^ static_cast<std::uint64_t>(worker_id);
    const std::uint32_t work = spec->critical_section_work;

    while (true) {
        if ((ops & (kCheckInterval - 1U)) == 0U) {
            if (cancel_flag->load(std::memory_order_acquire) ||
                (watchdog != nullptr && watchdog->should_abort())) {
                break;
            }
            if (deadline_ns > 0U && hal::monotonic_ns() >= deadline_ns) {
                break;
            }
        }
        if (max_iters_per_thread > 0U && ops >= max_iters_per_thread) {
            break;
        }

        switch (spec->primitive) {
        case ContentionPrimitive::StdMutex: {
            std::lock_guard<std::mutex> lock(shared->std_mtx);
            shared->guarded_val = splitmix_work(shared->guarded_val ^ ops, work);
            digest ^= shared->guarded_val;
            break;
        }
        case ContentionPrimitive::SpinLockTtas: {
            shared->spinlock.lock();
            shared->guarded_val = splitmix_work(shared->guarded_val ^ ops, work);
            digest ^= shared->guarded_val;
            shared->spinlock.unlock();
            break;
        }
        case ContentionPrimitive::AtomicCas: {
            std::uint64_t expected = shared->cas_val.load(std::memory_order_relaxed);
            std::uint64_t desired = splitmix_work(expected ^ ops, work);
            while (!shared->cas_val.compare_exchange_weak(
                expected, desired, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                desired = splitmix_work(expected ^ ops, work);
            }
            digest ^= desired;
            break;
        }
        }

        ++ops;
    }

    metrics->ops = ops;
    metrics->local_digest = digest;
}

} // namespace

StatusCode run_lock_contention(const LockContentionSpec& spec, StressResult& out_result,
                               engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::LockContention;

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

    const std::uint64_t per_thread_iters =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    SharedContentionState shared;
    shared.guarded_val = spec.common.seed;
    shared.cas_val.store(spec.common.seed, std::memory_order_relaxed);

    std::vector<WorkerMetrics> metrics(num_workers);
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
            workers.emplace_back(&contention_worker, &spec, &shared, &metrics[wid], wid, hw_cores,
                                 deadline_ns, per_thread_iters, watchdog, &start_barrier,
                                 num_workers, &cancel_flag);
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
    std::uint64_t checksum = shared.guarded_val ^ shared.cas_val.load(std::memory_order_acquire);
    for (const WorkerMetrics& wm : metrics) {
        total_ops += wm.ops;
        checksum ^= wm.local_digest;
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
