// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/types.hpp"
#include "kshar/watchdog.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

namespace kshar::stress {

enum class StressKind : std::uint8_t {
    FalseSharing = 0,
    LockContention = 1,
    CacheLadder = 2,
    BranchMisprediction = 3,
    SimdThroughput = 4,
    TlbPressure = 5,
    MemoryBandwidth = 6,
};

enum class ContentionPrimitive : std::uint8_t {
    StdMutex = 0,
    SpinLockTtas = 1,
    AtomicCas = 2,
};

struct StressCommonConfig {
    std::uint32_t threads = 0U;
    std::uint64_t duration_ms = 250U;
    std::uint64_t max_iterations = 0U;
    bool pin_threads = true;
    std::uint64_t seed = 0x9E3779B97F4A7C15ULL;
};

struct FalseSharingSpec {
    StressCommonConfig common{};
    bool padded_baseline = false;
    std::uint32_t stride_bytes = 8U;
};

struct LockContentionSpec {
    StressCommonConfig common{};
    ContentionPrimitive primitive = ContentionPrimitive::SpinLockTtas;
    std::uint32_t critical_section_work = 16U;
};

struct CacheLadderSpec {
    StressCommonConfig common{};
    std::uint64_t working_set_bytes = 32ULL * 1024ULL;
    std::uint32_t stride_bytes = 64U;
    std::uint32_t hops_per_batch = 1024U;
};

struct BranchMispredictionSpec {
    StressCommonConfig common{};
    std::uint64_t table_len = 4096U;
    double taken_probability = 0.5;
};

struct SimdThroughputSpec {
    StressCommonConfig common{};
    std::uint32_t vector_elements = 4096U;
    bool force_scalar = false;
};

struct TlbPressureSpec {
    StressCommonConfig common{};
    std::uint64_t span_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint32_t page_stride_bytes = 4096U;
};

struct MemoryBandwidthSpec {
    StressCommonConfig common{};
    std::uint64_t buffer_bytes_per_thread = 16ULL * 1024ULL * 1024ULL;
    std::uint32_t pattern = 0U;
};

struct StressResult {
    StatusCode status = StatusCode::Ok;
    StressKind kind = StressKind::FalseSharing;
    std::uint32_t threads_used = 0U;
    std::uint64_t total_ops = 0U;
    std::uint64_t bytes_touched = 0U;
    std::uint64_t elapsed_ns = 0U;
    double ops_per_sec = 0.0;
    double ns_per_op = 0.0;
    double bandwidth_gbps = 0.0;
    std::uint64_t checksum = 0U;
    bool aborted_by_watchdog = false;
};

inline bool wait_stress_barrier(std::atomic<std::uint64_t>& barrier, std::uint32_t total_threads,
                                const std::atomic<bool>& cancel_flag,
                                engine::Watchdog* watchdog) {
    barrier.fetch_add(1U, std::memory_order_acq_rel);
    while (barrier.load(std::memory_order_acquire) < total_threads) {
        if (cancel_flag.load(std::memory_order_acquire) ||
            (watchdog != nullptr && watchdog->should_abort())) {
            return false;
        }
        std::this_thread::yield();
    }
    return true;
}

inline void finalize_stress_metrics(StressResult& result, std::uint64_t elapsed_ns) noexcept {
    result.elapsed_ns = elapsed_ns;
    if (elapsed_ns > 0U && result.total_ops > 0U) {
        const double elapsed_sec = static_cast<double>(elapsed_ns) * 1.0e-9;
        result.ops_per_sec = static_cast<double>(result.total_ops) / elapsed_sec;
        result.ns_per_op = static_cast<double>(elapsed_ns) / static_cast<double>(result.total_ops);
        result.bandwidth_gbps =
            static_cast<double>(result.bytes_touched) / static_cast<double>(elapsed_ns);
    }
}

[[nodiscard]] KSHAR_API StatusCode run_false_sharing(const FalseSharingSpec& spec,
                                                     StressResult& out_result,
                                                     engine::Watchdog* watchdog = nullptr);

[[nodiscard]] KSHAR_API StatusCode run_lock_contention(const LockContentionSpec& spec,
                                                       StressResult& out_result,
                                                       engine::Watchdog* watchdog = nullptr);

[[nodiscard]] KSHAR_API StatusCode run_cache_ladder(const CacheLadderSpec& spec,
                                                    StressResult& out_result,
                                                    engine::Watchdog* watchdog = nullptr);

[[nodiscard]] KSHAR_API StatusCode run_branch_misprediction(const BranchMispredictionSpec& spec,
                                                            StressResult& out_result,
                                                            engine::Watchdog* watchdog = nullptr);

[[nodiscard]] KSHAR_API StatusCode run_simd_throughput(const SimdThroughputSpec& spec,
                                                       StressResult& out_result,
                                                       engine::Watchdog* watchdog = nullptr);

[[nodiscard]] KSHAR_API StatusCode run_tlb_pressure(const TlbPressureSpec& spec,
                                                    StressResult& out_result,
                                                    engine::Watchdog* watchdog = nullptr);

[[nodiscard]] KSHAR_API StatusCode run_memory_bandwidth(const MemoryBandwidthSpec& spec,
                                                        StressResult& out_result,
                                                        engine::Watchdog* watchdog = nullptr);

} // namespace kshar::stress
