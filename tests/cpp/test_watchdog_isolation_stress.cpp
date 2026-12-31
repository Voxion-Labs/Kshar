// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/stress.hpp"
#include "kshar/types.hpp"
#include "kshar/watchdog.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

using kshar::StatusCode;
using kshar::engine::DeterministicScheduler;
using kshar::engine::RuntimeConfig;
using kshar::engine::RuntimeSession;
using kshar::engine::SchedulerConfig;
using kshar::engine::ScopedWatchdog;
using kshar::engine::Watchdog;
using kshar::engine::WatchdogPolicy;
using kshar::stress::FalseSharingSpec;
using kshar::stress::LockContentionSpec;
using kshar::stress::MemoryBandwidthSpec;
using kshar::stress::SimdThroughputSpec;
using kshar::stress::StressResult;

int test_pre_tripped_watchdog_aborts_stress() {
    WatchdogPolicy policy{};
    policy.wall_timeout_ms = 0U;
    policy.max_rss_bytes = 0U;
    policy.max_temp_celsius = 0.0;
    policy.poll_interval_ms = 10U;

    Watchdog wd(policy);
    KSHAR_CHECK(wd.start() == StatusCode::Ok);
    wd.request_abort(StatusCode::ThermalAbort);
    KSHAR_CHECK(wd.should_abort());

    FalseSharingSpec fs{};
    fs.common.threads = 2U;
    fs.common.duration_ms = 200U;
    fs.common.max_iterations = 100'000ULL;
    fs.common.pin_threads = false;
    StressResult fs_res{};
    const StatusCode fs_rc = kshar::stress::run_false_sharing(fs, fs_res, &wd);
    const bool fs_aborted = (fs_rc == StatusCode::ThermalAbort) || fs_res.aborted_by_watchdog;
    KSHAR_CHECK(fs_aborted);

    LockContentionSpec lc{};
    lc.common.threads = 2U;
    lc.common.duration_ms = 200U;
    lc.common.max_iterations = 100'000ULL;
    lc.common.pin_threads = false;
    StressResult lc_res{};
    const StatusCode lc_rc = kshar::stress::run_lock_contention(lc, lc_res, &wd);
    const bool lc_aborted = (lc_rc == StatusCode::ThermalAbort) || lc_res.aborted_by_watchdog;
    KSHAR_CHECK(lc_aborted);

    wd.stop();
    KSHAR_CHECK(wd.abort_reason() == StatusCode::ThermalAbort);
    return 0;
}

int test_wall_timeout_preempts_long_stress_run() {
    WatchdogPolicy policy{};
    policy.wall_timeout_ms = 35U;
    policy.max_rss_bytes = 0U;
    policy.max_temp_celsius = 0.0;
    policy.poll_interval_ms = 10U;

    Watchdog wd(policy);
    ScopedWatchdog scoped(wd);
    KSHAR_CHECK(scoped.start_status() == StatusCode::Ok);

    SimdThroughputSpec simd{};
    simd.common.threads = 2U;
    simd.common.duration_ms = 5000U;
    simd.common.max_iterations = 0ULL;
    simd.common.pin_threads = false;
    simd.vector_elements = 2048U;

    StressResult res{};
    const StatusCode rc = kshar::stress::run_simd_throughput(simd, res, &wd);
    const bool wall_aborted = (rc == StatusCode::Timeout) || res.aborted_by_watchdog;
    KSHAR_CHECK(wall_aborted);
    KSHAR_CHECK(wd.should_abort());
    KSHAR_CHECK(wd.abort_reason() == StatusCode::Timeout);
    return 0;
}

int test_all_kernels_complete_cleanly_under_watchdog() {
    WatchdogPolicy policy{};
    policy.wall_timeout_ms = 10'000U;
    policy.max_rss_bytes = 0U;
    policy.max_temp_celsius = 0.0;
    policy.poll_interval_ms = 50U;

    Watchdog wd(policy);
    ScopedWatchdog scoped(wd);
    KSHAR_CHECK(scoped.start_status() == StatusCode::Ok);

    MemoryBandwidthSpec bw{};
    bw.common.threads = 2U;
    bw.common.duration_ms = 20U;
    bw.common.max_iterations = 16U;
    bw.common.pin_threads = false;
    bw.buffer_bytes_per_thread = 256ULL * 1024ULL;
    bw.pattern = 1U;

    StressResult bw_res{};
    KSHAR_CHECK(kshar::stress::run_memory_bandwidth(bw, bw_res, &wd) == StatusCode::Ok);
    KSHAR_CHECK(!bw_res.aborted_by_watchdog);
    KSHAR_CHECK(bw_res.total_ops > 0U);
    KSHAR_CHECK(bw_res.bytes_touched > 0U);

    kshar::stress::CacheLadderSpec cl{};
    cl.common.threads = 1U;
    cl.common.duration_ms = 15U;
    cl.common.max_iterations = 64U;
    cl.common.pin_threads = false;
    cl.working_set_bytes = 16ULL * 1024ULL;
    cl.stride_bytes = 64U;
    cl.hops_per_batch = 128U;
    StressResult cl_res{};
    KSHAR_CHECK(kshar::stress::run_cache_ladder(cl, cl_res, &wd) == StatusCode::Ok);
    KSHAR_CHECK(cl_res.total_ops > 0U);

    return 0;
}

StatusCode counting_shard(std::uint32_t /*worker_id*/, std::uint64_t item_begin,
                          std::uint64_t item_end, kshar::DeterministicRng& /*rng*/,
                          const Watchdog* watchdog, void* user_ctx) {
    auto* atomic_sum = static_cast<std::atomic<std::uint64_t>*>(user_ctx);
    if (watchdog != nullptr && watchdog->should_abort()) {
        return watchdog->abort_reason();
    }
    atomic_sum->fetch_add(item_end - item_begin, std::memory_order_relaxed);
    return StatusCode::Ok;
}

int test_repeated_runtime_sessions_and_concurrent_restart() {
    for (std::uint64_t run = 1U; run <= 4U; ++run) {
        RuntimeConfig cfg{};
        cfg.campaign_seed = 0x10203040ULL + run;
        cfg.run_id = run;
        cfg.worker_threads = 2U;
        cfg.pin_threads = false;
        cfg.watchdog.wall_timeout_ms = 4000U;
        cfg.watchdog.max_rss_bytes = 0U;
        cfg.watchdog.max_temp_celsius = 0.0;

        RuntimeSession session(cfg);
        KSHAR_CHECK(session.start() == StatusCode::Ok);

        std::atomic<std::uint64_t> item_sum{0U};
        KSHAR_CHECK(session.dispatch_shards(513ULL, static_cast<std::uint32_t>(run),
                                            &counting_shard, &item_sum) == StatusCode::Ok);
        KSHAR_CHECK(item_sum.load(std::memory_order_relaxed) == 513ULL);

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const kshar::engine::RuntimeSummary summary = session.stop();
        KSHAR_CHECK(summary.status == StatusCode::Ok);
        KSHAR_CHECK(!summary.watchdog.running);
    }

    SchedulerConfig scfg{};
    scfg.num_workers = 4U;
    scfg.pin_threads = false;
    scfg.campaign_seed = 999ULL;
    scfg.run_id = 12U;
    DeterministicScheduler sched(scfg);
    std::atomic<std::uint64_t> total{0U};
    KSHAR_CHECK(sched.parallel_for_shards(1024ULL, 3U, &counting_shard, &total) == StatusCode::Ok);
    KSHAR_CHECK(total.load(std::memory_order_relaxed) == 1024ULL);
    return 0;
}

} // namespace

int main() {
    if (test_pre_tripped_watchdog_aborts_stress() != 0) {
        return 1;
    }
    if (test_wall_timeout_preempts_long_stress_run() != 0) {
        return 1;
    }
    if (test_all_kernels_complete_cleanly_under_watchdog() != 0) {
        return 1;
    }
    if (test_repeated_runtime_sessions_and_concurrent_restart() != 0) {
        return 1;
    }
    return 0;
}
