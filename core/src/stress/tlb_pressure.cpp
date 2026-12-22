// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::uint64_t kHopsPerBatch = 128ULL;
constexpr std::size_t kDefaultOsPageBytes = 4096U;
constexpr std::size_t kDefaultSetRotation = 11U;

struct GuardedBufferScope {
    hal::GuardedBuffer buffer{};

    GuardedBufferScope() = default;
    GuardedBufferScope(const GuardedBufferScope&) = delete;
    GuardedBufferScope& operator=(const GuardedBufferScope&) = delete;
    GuardedBufferScope(GuardedBufferScope&&) = delete;
    GuardedBufferScope& operator=(GuardedBufferScope&&) = delete;

    ~GuardedBufferScope() noexcept {
        hal::free_guarded_buffer(buffer);
    }
};

struct alignas(kCacheLineBytes) TlbWorkerMetrics {
    std::uint64_t hops = 0U;
    std::uint64_t end_slot = 0U;
};

struct TlbLayout {
    std::size_t num_pages = 0U;
    std::size_t stride_u64 = 1U;
    std::size_t line_slots = 1U;
    std::size_t line_u64 = 1U;
    std::size_t coprime_step = 1U;
    std::size_t arena_bytes = 0U;
};

struct TlbWorkerContext {
    const std::uint64_t* arena = nullptr;
    TlbLayout layout{};
    std::uint32_t hw_cores = 1U;
    bool pin_threads = true;
    std::uint64_t deadline_ns = 0U;
    std::uint64_t max_hops_per_thread = 0U;
    std::uint32_t total_threads = 1U;
    engine::Watchdog* watchdog = nullptr;
    std::atomic<std::uint64_t>* start_barrier = nullptr;
    const std::atomic<bool>* cancel_flag = nullptr;
};

[[nodiscard]] std::size_t page_slot_u64(std::size_t page_idx, const TlbLayout& layout) noexcept {
    // Rotate intra-page cache-line offsets coprime to line_slots so VIPT L1D sets do not alias.
    const std::size_t intra_line =
        (layout.line_slots > 1U) ? ((page_idx * layout.coprime_step) % layout.line_slots) : 0U;
    return (page_idx * layout.stride_u64) + (intra_line * layout.line_u64);
}

[[nodiscard]] StatusCode compute_tlb_layout(const TlbPressureSpec& spec,
                                            const hal::TopologyInfo& topo,
                                            TlbLayout& out_layout) noexcept {
    if ((spec.common.duration_ms == 0U && spec.common.max_iterations == 0U) ||
        spec.page_stride_bytes < sizeof(std::uint64_t) ||
        spec.span_bytes < spec.page_stride_bytes) {
        return StatusCode::InvalidArgument;
    }

    const std::size_t os_page_bytes =
        std::max<std::size_t>(topo.page_size_bytes, kDefaultOsPageBytes);
    const std::size_t stride_u64 = std::max<std::size_t>(
        1U, (static_cast<std::size_t>(spec.page_stride_bytes) + (sizeof(std::uint64_t) - 1U)) /
                sizeof(std::uint64_t));
    const std::size_t node_bytes = stride_u64 * sizeof(std::uint64_t);
    const std::uint64_t num_pages_u64 =
        spec.span_bytes / static_cast<std::uint64_t>(node_bytes);

    if (num_pages_u64 < 2U) {
        return StatusCode::InvalidArgument;
    }
    if (num_pages_u64 > std::numeric_limits<std::size_t>::max() / node_bytes) {
        return StatusCode::MemoryLimitExceeded;
    }

    const auto num_pages = static_cast<std::size_t>(num_pages_u64);
    const std::size_t window_bytes = std::min<std::size_t>(node_bytes, os_page_bytes);
    const std::size_t line_slots = std::max<std::size_t>(1U, window_bytes / kCacheLineBytes);
    const std::size_t line_u64 = std::max<std::size_t>(1U, kCacheLineBytes / sizeof(std::uint64_t));
    const std::size_t coprime_step =
        (line_slots > 1U && std::gcd(kDefaultSetRotation, line_slots) == 1U)
            ? kDefaultSetRotation
            : std::size_t{1U};

    out_layout.num_pages = num_pages;
    out_layout.stride_u64 = stride_u64;
    out_layout.line_slots = line_slots;
    out_layout.line_u64 = line_u64;
    out_layout.coprime_step = coprime_step;
    out_layout.arena_bytes = num_pages * node_bytes;
    return StatusCode::Ok;
}

// Construct a uniform single-cycle Hamiltonian pointer chain across virtual pages directly inside
// the guarded arena via in-place Sattolo swaps (O(1) auxiliary memory), faulting pages eagerly.
[[nodiscard]] bool build_tlb_cycle(std::uint64_t* arena, const TlbLayout& layout,
                                   DeterministicRng& rng, engine::Watchdog* watchdog) noexcept {
    for (std::size_t p = 0U; p < layout.num_pages; ++p) {
        if ((p & 4095U) == 0U && watchdog != nullptr && watchdog->should_abort()) {
            return false;
        }
        const std::size_t slot = page_slot_u64(p, layout);
        arena[slot] = static_cast<std::uint64_t>(slot);
    }

    for (std::size_t i = layout.num_pages - 1U; i > 0U; --i) {
        if ((i & 4095U) == 0U && watchdog != nullptr && watchdog->should_abort()) {
            return false;
        }
        const std::size_t j =
            static_cast<std::size_t>(rng.uniform_index(static_cast<std::uint64_t>(i)));
        const std::size_t slot_i = page_slot_u64(i, layout);
        const std::size_t slot_j = page_slot_u64(j, layout);
        std::swap(arena[slot_i], arena[slot_j]);
    }
    return true;
}

void tlb_pressure_worker(const TlbWorkerContext* ctx, std::uint32_t worker_id,
                         TlbWorkerMetrics* metrics) {
    if (ctx->pin_threads && ctx->hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % ctx->hw_cores));
    }

    if (!wait_stress_barrier(*ctx->start_barrier, ctx->total_threads, *ctx->cancel_flag,
                             ctx->watchdog)) {
        return;
    }

    const std::size_t start_page =
        (static_cast<std::size_t>(worker_id) * ctx->layout.num_pages) /
        static_cast<std::size_t>(ctx->total_threads);
    std::uint64_t cur = static_cast<std::uint64_t>(page_slot_u64(start_page, ctx->layout));
    std::uint64_t total_hops = 0U;

    while (true) {
        if (ctx->cancel_flag->load(std::memory_order_acquire) ||
            (ctx->watchdog != nullptr && ctx->watchdog->should_abort())) {
            break;
        }
        if (ctx->max_hops_per_thread > 0U && total_hops >= ctx->max_hops_per_thread) {
            break;
        }
        if (ctx->deadline_ns > 0U && hal::monotonic_ns() >= ctx->deadline_ns) {
            break;
        }

        const std::uint64_t batch =
            (ctx->max_hops_per_thread > 0U)
                ? std::min<std::uint64_t>(kHopsPerBatch, ctx->max_hops_per_thread - total_hops)
                : kHopsPerBatch;

        for (std::uint64_t step = 0U; step < batch; ++step) {
            cur = ctx->arena[cur];
        }
        total_hops += batch;
    }

    metrics->hops = total_hops;
    metrics->end_slot = cur;
}

} // namespace

StatusCode run_tlb_pressure(const TlbPressureSpec& spec, StressResult& out_result,
                            engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::TlbPressure;

    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.aborted_by_watchdog = true;
        out_result.status = watchdog->abort_reason();
        return out_result.status;
    }

    const hal::TopologyInfo topo = hal::probe_topology();
    TlbLayout layout{};
    const StatusCode layout_status = compute_tlb_layout(spec, topo, layout);
    if (layout_status != StatusCode::Ok) {
        out_result.status = layout_status;
        return layout_status;
    }

    GuardedBufferScope guarded{};
    const StatusCode alloc_status = hal::allocate_guarded_buffer(layout.arena_bytes, guarded.buffer);
    if (alloc_status != StatusCode::Ok) {
        out_result.status = alloc_status;
        return alloc_status;
    }

    auto* arena = static_cast<std::uint64_t*>(guarded.buffer.base);
    DeterministicRng rng(
        SeedKey{spec.common.seed, 0ULL, 0U, static_cast<std::uint32_t>(StressKind::TlbPressure)});
    if (!build_tlb_cycle(arena, layout, rng, watchdog)) {
        out_result.aborted_by_watchdog = true;
        out_result.status =
            (watchdog != nullptr) ? watchdog->abort_reason() : StatusCode::Timeout;
        return out_result.status;
    }

    const std::uint32_t hw_cores = hal::hardware_concurrency_clamped();
    const std::uint32_t num_workers =
        (spec.common.threads == 0U) ? hw_cores : std::max<std::uint32_t>(spec.common.threads, 1U);
    out_result.threads_used = num_workers;

    const std::uint64_t per_thread_hops =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    std::vector<TlbWorkerMetrics> metrics(num_workers);
    std::atomic<std::uint64_t> start_barrier{0U};
    std::atomic<bool> cancel_flag{false};

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t deadline_ns =
        (spec.common.duration_ms > 0U) ? (start_ns + (spec.common.duration_ms * kNsPerMs)) : 0U;

    const TlbWorkerContext ctx{
        .arena = arena,
        .layout = layout,
        .hw_cores = hw_cores,
        .pin_threads = spec.common.pin_threads,
        .deadline_ns = deadline_ns,
        .max_hops_per_thread = per_thread_hops,
        .total_threads = num_workers,
        .watchdog = watchdog,
        .start_barrier = &start_barrier,
        .cancel_flag = &cancel_flag,
    };

    std::vector<std::thread> workers;
    workers.reserve(num_workers);
    bool spawn_failed = false;
    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        try {
            workers.emplace_back(&tlb_pressure_worker, &ctx, wid, &metrics[wid]);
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
    for (const TlbWorkerMetrics& wm : metrics) {
        total_hops += wm.hops;
        checksum ^= wm.end_slot;
    }

    const std::uint64_t bytes_per_hop = std::min<std::uint64_t>(
        kCacheLineBytes, static_cast<std::uint64_t>(layout.stride_u64 * sizeof(std::uint64_t)));
    out_result.total_ops = total_hops;
    out_result.bytes_touched = total_hops * bytes_per_hop;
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
