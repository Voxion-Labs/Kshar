// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/watchdog.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <csignal>
#endif

#if defined(__SANITIZE_THREAD__)
#define KSHAR_TEST_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define KSHAR_TEST_UNDER_TSAN 1
#else
#define KSHAR_TEST_UNDER_TSAN 0
#endif
#else
#define KSHAR_TEST_UNDER_TSAN 0
#endif

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

struct AbortHookState {
    std::atomic<int> call_count{0};
    std::atomic<std::int32_t> reason_code{0};
};

void record_abort_hook(kshar::StatusCode reason, void* user_ctx) noexcept {
    auto* state = static_cast<AbortHookState*>(user_ctx);
    state->reason_code.store(static_cast<std::int32_t>(reason), std::memory_order_release);
    state->call_count.fetch_add(1, std::memory_order_acq_rel);
}

kshar::StatusCode sandbox_ok_task(void* user_ctx) {
    auto* value = static_cast<int*>(user_ctx);
    *value = 73;
    return kshar::StatusCode::Ok;
}

#if KSHAR_TEST_UNDER_TSAN == 0
kshar::StatusCode sandbox_fault_task(void* user_ctx) {
    static_cast<void>(user_ctx);
#if defined(_WIN32)
    RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, 0U, 0U, nullptr);
#else
    static_cast<void>(std::raise(SIGILL));
#endif
    return kshar::StatusCode::Ok;
}
#endif

struct ShardFillContext {
    std::vector<std::uint64_t>* values = nullptr;
    std::vector<std::uint8_t>* visited = nullptr;
    std::int32_t fail_worker = -1;
};

kshar::StatusCode fill_shard_task(std::uint32_t worker_id, std::uint64_t item_begin,
                                  std::uint64_t item_end, kshar::DeterministicRng& rng,
                                  const kshar::engine::Watchdog* watchdog, void* user_ctx) {
    auto* ctx = static_cast<ShardFillContext*>(user_ctx);
    if (ctx->fail_worker >= 0 && static_cast<std::uint32_t>(ctx->fail_worker) == worker_id) {
        return kshar::StatusCode::OutOfBounds;
    }
    for (std::uint64_t idx = item_begin; idx < item_end; ++idx) {
        if (watchdog != nullptr && watchdog->should_abort()) {
            return watchdog->abort_reason();
        }
        const std::size_t pos = static_cast<std::size_t>(idx);
        (*ctx->values)[pos] = rng.next_u64() ^ idx;
        (*ctx->visited)[pos] = 1U;
    }
    return kshar::StatusCode::Ok;
}

int test_watchdog_wall_timeout() {
    kshar::engine::WatchdogPolicy policy{};
    policy.wall_timeout_ms = 40U;
    policy.max_rss_bytes = 0U;
    policy.max_temp_celsius = 0.0;
    policy.poll_interval_ms = 10U;

    AbortHookState hook_state{};
    kshar::engine::Watchdog wd(policy);
    {
        kshar::engine::ScopedWatchdog scoped(wd, &record_abort_hook, &hook_state);
        KSHAR_CHECK(scoped.start_status() == kshar::StatusCode::Ok);
        const kshar::StatusCode dup_rc = wd.start(&record_abort_hook, &hook_state);
        KSHAR_CHECK(dup_rc == kshar::StatusCode::InvalidArgument);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        while (!wd.should_abort() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        KSHAR_CHECK(wd.should_abort());
        KSHAR_CHECK(wd.abort_reason() == kshar::StatusCode::Timeout);
    }

    const kshar::engine::WatchdogTelemetry snap = wd.snapshot();
    KSHAR_CHECK(!snap.running);
    KSHAR_CHECK(snap.poll_count >= 1U);
    KSHAR_CHECK(snap.abort_reason == kshar::StatusCode::Timeout);
    KSHAR_CHECK(snap.elapsed_ns >= 30'000'000ULL);
    KSHAR_CHECK(hook_state.call_count.load(std::memory_order_acquire) == 1);
    KSHAR_CHECK(hook_state.reason_code.load(std::memory_order_acquire) ==
                static_cast<std::int32_t>(kshar::StatusCode::Timeout));
    return 0;
}

int test_watchdog_rss_and_first_latch() {
    kshar::engine::WatchdogPolicy rss_policy{};
    rss_policy.wall_timeout_ms = 0U;
    rss_policy.max_rss_bytes = 1U;
    rss_policy.max_temp_celsius = 0.0;
    rss_policy.poll_interval_ms = 10U;

    kshar::engine::Watchdog rss_wd(rss_policy);
    const kshar::StatusCode rc = rss_wd.check_now();
    KSHAR_CHECK(rc == kshar::StatusCode::MemoryLimitExceeded);
    KSHAR_CHECK(rss_wd.should_abort());
    KSHAR_CHECK(rss_wd.snapshot().peak_rss_bytes > 1U);

    kshar::engine::WatchdogPolicy manual_policy{};
    manual_policy.wall_timeout_ms = 0U;
    manual_policy.max_rss_bytes = 0U;
    manual_policy.max_temp_celsius = 0.0;
    AbortHookState hook_state{};
    kshar::engine::Watchdog manual_wd(manual_policy);
    KSHAR_CHECK(manual_wd.start(&record_abort_hook, &hook_state) == kshar::StatusCode::Ok);
    manual_wd.request_abort(kshar::StatusCode::ThermalAbort);
    manual_wd.request_abort(kshar::StatusCode::Timeout);
    manual_wd.stop();

    KSHAR_CHECK(manual_wd.abort_reason() == kshar::StatusCode::ThermalAbort);
    KSHAR_CHECK(hook_state.call_count.load(std::memory_order_acquire) == 1);
    KSHAR_CHECK(hook_state.reason_code.load(std::memory_order_acquire) ==
                static_cast<std::int32_t>(kshar::StatusCode::ThermalAbort));
    return 0;
}

int test_sandbox_isolation() {
    const kshar::engine::SandboxResult null_res =
        kshar::engine::execute_sandboxed(nullptr, nullptr);
    KSHAR_CHECK(null_res.status == kshar::StatusCode::InvalidArgument);
    KSHAR_CHECK(!null_res.fault_trapped);

    int out_val = 0;
    const kshar::engine::SandboxResult ok_res =
        kshar::engine::execute_sandboxed(&sandbox_ok_task, &out_val);
    KSHAR_CHECK(ok_res.status == kshar::StatusCode::Ok);
    KSHAR_CHECK(!ok_res.fault_trapped);
    KSHAR_CHECK(out_val == 73);

#if KSHAR_TEST_UNDER_TSAN == 0
    const kshar::engine::SandboxResult trap_res =
        kshar::engine::execute_sandboxed(&sandbox_fault_task, nullptr);
    KSHAR_CHECK(trap_res.status == kshar::StatusCode::SandboxFault);
    KSHAR_CHECK(trap_res.fault_trapped);
#if defined(_WIN32)
    KSHAR_CHECK(trap_res.seh_exception_code == EXCEPTION_INT_DIVIDE_BY_ZERO);
#else
    KSHAR_CHECK(trap_res.native_signal == SIGILL);
#endif

    out_val = 0;
    const kshar::engine::SandboxResult after_res =
        kshar::engine::execute_sandboxed(&sandbox_ok_task, &out_val);
    KSHAR_CHECK(after_res.status == kshar::StatusCode::Ok);
    KSHAR_CHECK(out_val == 73);
#endif
    return 0;
}

int test_scheduler_sharded_determinism() {
    constexpr std::uint64_t kItems = 2049ULL;
    kshar::engine::SchedulerConfig cfg{};
    cfg.num_workers = 4U;
    cfg.pin_threads = false;
    cfg.campaign_seed = 0x1122334455667788ULL;
    cfg.run_id = 9U;

    kshar::engine::DeterministicScheduler sched_a(cfg);
    kshar::engine::DeterministicScheduler sched_b(cfg);
    KSHAR_CHECK(sched_a.worker_count() == 4U);
    KSHAR_CHECK(sched_a.parallel_for_shards(10U, 0U, nullptr, nullptr) ==
                kshar::StatusCode::InvalidArgument);
    KSHAR_CHECK(sched_a.parallel_for_shards(0U, 0U, &fill_shard_task, nullptr) ==
                kshar::StatusCode::Ok);

    std::vector<std::uint64_t> values_a(static_cast<std::size_t>(kItems), 0ULL);
    std::vector<std::uint8_t> visited_a(static_cast<std::size_t>(kItems), 0U);
    ShardFillContext ctx_a{&values_a, &visited_a, -1};
    KSHAR_CHECK(sched_a.parallel_for_shards(kItems, 3U, &fill_shard_task, &ctx_a) ==
                kshar::StatusCode::Ok);

    std::vector<std::uint64_t> values_b(static_cast<std::size_t>(kItems), 0ULL);
    std::vector<std::uint8_t> visited_b(static_cast<std::size_t>(kItems), 0U);
    ShardFillContext ctx_b{&values_b, &visited_b, -1};
    KSHAR_CHECK(sched_b.parallel_for_shards(kItems, 3U, &fill_shard_task, &ctx_b) ==
                kshar::StatusCode::Ok);

    for (const std::uint8_t seen : visited_a) {
        KSHAR_CHECK(seen == 1U);
    }
    KSHAR_CHECK(values_a == values_b);

    ShardFillContext fail_ctx{&values_a, &visited_a, 2};
    KSHAR_CHECK(sched_a.parallel_for_shards(kItems, 3U, &fill_shard_task, &fail_ctx) ==
                kshar::StatusCode::OutOfBounds);
    return 0;
}

int test_runtime_session_lifecycle() {
    kshar::engine::RuntimeConfig cfg{};
    cfg.campaign_seed = 0xDEADBEEFCAFEBABEULL;
    cfg.run_id = 42U;
    cfg.worker_threads = 2U;
    cfg.pin_threads = false;
    cfg.enable_sandbox = true;
    cfg.watchdog.wall_timeout_ms = 5000U;
    cfg.watchdog.max_rss_bytes = 0U;
    cfg.watchdog.max_temp_celsius = 0.0;
    cfg.watchdog.poll_interval_ms = 15U;

    kshar::engine::RuntimeSession session(cfg);
    KSHAR_CHECK(session.topology().logical_cores >= 1U);
    KSHAR_CHECK(session.timer_calibration().ticks_per_sec > 0U);
    KSHAR_CHECK(session.start() == kshar::StatusCode::Ok);
    KSHAR_CHECK(session.start() == kshar::StatusCode::InvalidArgument);

    int out_val = 0;
    const kshar::engine::SandboxResult guarded_res =
        session.run_guarded(&sandbox_ok_task, &out_val);
    KSHAR_CHECK(guarded_res.status == kshar::StatusCode::Ok);
    KSHAR_CHECK(out_val == 73);

    constexpr std::uint64_t kItems = 256ULL;
    std::vector<std::uint64_t> values(static_cast<std::size_t>(kItems), 0ULL);
    std::vector<std::uint8_t> visited(static_cast<std::size_t>(kItems), 0U);
    ShardFillContext ctx{&values, &visited, -1};
    KSHAR_CHECK(session.dispatch_shards(kItems, 7U, &fill_shard_task, &ctx) ==
                kshar::StatusCode::Ok);

    kshar::DeterministicRng expected_w0 = session.make_rng(0U, 7U);
    KSHAR_CHECK(values[0] == (expected_w0.next_u64() ^ 0ULL));

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const kshar::engine::RuntimeSummary summary = session.stop();
    KSHAR_CHECK(summary.status == kshar::StatusCode::Ok);
    KSHAR_CHECK(!summary.watchdog.running);
    KSHAR_CHECK(summary.total_elapsed_ns > 0U);
    return 0;
}

} // namespace

int main() {
    if (test_watchdog_wall_timeout() != 0) {
        return 1;
    }
    if (test_watchdog_rss_and_first_latch() != 0) {
        return 1;
    }
    if (test_sandbox_isolation() != 0) {
        return 1;
    }
    if (test_scheduler_sharded_determinism() != 0) {
        return 1;
    }
    if (test_runtime_session_lifecycle() != 0) {
        return 1;
    }
    return 0;
}
