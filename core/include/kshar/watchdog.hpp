// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/hal.hpp"
#include "kshar/types.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace kshar::engine {

struct WatchdogPolicy {
    std::uint64_t wall_timeout_ms = 30'000U;
    std::uint64_t max_rss_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
    double max_temp_celsius = 95.0;
    std::uint32_t poll_interval_ms = 25U;
};

[[nodiscard]] constexpr WatchdogPolicy
make_watchdog_policy(const DurationBounds& bounds, std::uint32_t poll_interval_ms = 25U) noexcept {
    return WatchdogPolicy{
        .wall_timeout_ms = bounds.wall_timeout_ms,
        .max_rss_bytes = bounds.max_rss_bytes,
        .max_temp_celsius = bounds.max_temp_celsius,
        .poll_interval_ms = poll_interval_ms,
    };
}

struct WatchdogTelemetry {
    std::uint64_t start_ns = 0U;
    std::uint64_t elapsed_ns = 0U;
    std::uint64_t peak_rss_bytes = 0U;
    double peak_temp_celsius = -1.0;
    std::uint64_t poll_count = 0U;
    StatusCode abort_reason = StatusCode::Ok;
    bool running = false;
    hal::SystemTelemetrySnapshot last_sample{};
};

using AbortHook = void (*)(StatusCode reason, void* user_ctx) noexcept;

// Asynchronous + synchronous resource watchdog enforcing hard wall-clock, RSS, and thermal limits.
class KSHAR_API Watchdog {
public:
    explicit Watchdog(WatchdogPolicy policy = WatchdogPolicy{}) noexcept;
    ~Watchdog();

    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;
    Watchdog(Watchdog&&) = delete;
    Watchdog& operator=(Watchdog&&) = delete;

    [[nodiscard]] StatusCode start(AbortHook hook = nullptr, void* user_ctx = nullptr);
    void stop();

    void request_abort(StatusCode reason);
    [[nodiscard]] StatusCode check_now();

    [[nodiscard]] bool should_abort() const noexcept;
    [[nodiscard]] StatusCode abort_reason() const noexcept;
    [[nodiscard]] const WatchdogPolicy& policy() const noexcept;
    [[nodiscard]] WatchdogTelemetry snapshot() const;

private:
    void monitor_loop();
    void dispatch_abort_hook(StatusCode reason);

    WatchdogPolicy policy_{};
    std::atomic<bool> abort_requested_{false};
    std::atomic<std::int32_t> abort_reason_{static_cast<std::int32_t>(StatusCode::Ok)};
    std::atomic<bool> hook_dispatched_{false};

    mutable std::mutex state_mutex_;
    std::condition_variable cv_;
    std::thread monitor_thread_;

    bool running_ = false;
    bool stop_requested_ = false;
    AbortHook abort_hook_ = nullptr;
    void* hook_ctx_ = nullptr;

    std::uint64_t start_ns_ = 0U;
    std::uint64_t last_elapsed_ns_ = 0U;
    std::uint64_t peak_rss_bytes_ = 0U;
    double peak_temp_celsius_ = -1.0;
    std::uint64_t poll_count_ = 0U;
    hal::SystemTelemetrySnapshot last_sample_{};
};

class KSHAR_API ScopedWatchdog {
public:
    ScopedWatchdog(Watchdog& watchdog, AbortHook hook = nullptr, void* user_ctx = nullptr);
    ~ScopedWatchdog();

    ScopedWatchdog(const ScopedWatchdog&) = delete;
    ScopedWatchdog& operator=(const ScopedWatchdog&) = delete;
    ScopedWatchdog(ScopedWatchdog&&) = delete;
    ScopedWatchdog& operator=(ScopedWatchdog&&) = delete;

    [[nodiscard]] StatusCode start_status() const noexcept {
        return start_status_;
    }

private:
    Watchdog& watchdog_;
    StatusCode start_status_ = StatusCode::Ok;
};

using SandboxFn = StatusCode (*)(void* user_ctx);

struct SandboxResult {
    StatusCode status = StatusCode::Ok;
    std::int32_t native_signal = 0;
    std::uint32_t seh_exception_code = 0U;
    bool fault_trapped = false;
};

[[nodiscard]] KSHAR_API SandboxResult execute_sandboxed(SandboxFn fn, void* user_ctx);

struct SchedulerConfig {
    std::uint32_t num_workers = 0U;
    bool pin_threads = false;
    std::uint64_t campaign_seed = 0x9E3779B97F4A7C15ULL;
    std::uint64_t run_id = 0U;
};

using ShardedTaskFn = StatusCode (*)(std::uint32_t worker_id, std::uint64_t item_begin,
                                     std::uint64_t item_end, DeterministicRng& rng,
                                     const Watchdog* watchdog, void* user_ctx);

class KSHAR_API DeterministicScheduler {
public:
    explicit DeterministicScheduler(SchedulerConfig config = SchedulerConfig{});
    ~DeterministicScheduler() = default;

    DeterministicScheduler(const DeterministicScheduler&) = delete;
    DeterministicScheduler& operator=(const DeterministicScheduler&) = delete;
    DeterministicScheduler(DeterministicScheduler&&) = delete;
    DeterministicScheduler& operator=(DeterministicScheduler&&) = delete;

    [[nodiscard]] std::uint32_t worker_count() const noexcept;
    [[nodiscard]] StatusCode parallel_for_shards(std::uint64_t total_items, std::uint32_t op_id,
                                                 ShardedTaskFn fn, void* user_ctx,
                                                 Watchdog* watchdog = nullptr);

private:
    SchedulerConfig config_{};
    std::uint32_t resolved_workers_ = 1U;
};

struct RuntimeConfig {
    std::uint64_t campaign_seed = 0x9E3779B97F4A7C15ULL;
    std::uint64_t run_id = 0U;
    std::uint32_t worker_threads = 0U;
    bool pin_threads = false;
    bool enable_sandbox = true;
    WatchdogPolicy watchdog{};
};

struct RuntimeSummary {
    StatusCode status = StatusCode::Ok;
    hal::TopologyInfo topology;
    hal::TimerCalibration timer{};
    WatchdogTelemetry watchdog{};
    std::uint64_t total_elapsed_ns = 0U;
};

class KSHAR_API RuntimeSession {
public:
    explicit RuntimeSession(RuntimeConfig config = RuntimeConfig{});
    ~RuntimeSession();

    RuntimeSession(const RuntimeSession&) = delete;
    RuntimeSession& operator=(const RuntimeSession&) = delete;
    RuntimeSession(RuntimeSession&&) = delete;
    RuntimeSession& operator=(RuntimeSession&&) = delete;

    [[nodiscard]] const RuntimeConfig& config() const noexcept;
    [[nodiscard]] const hal::TopologyInfo& topology() const noexcept;
    [[nodiscard]] const hal::TimerCalibration& timer_calibration() const noexcept;
    [[nodiscard]] Watchdog& watchdog() noexcept;
    [[nodiscard]] DeterministicScheduler& scheduler() noexcept;

    [[nodiscard]] DeterministicRng make_rng(std::uint32_t worker_id,
                                            std::uint32_t op_id) const noexcept;
    [[nodiscard]] StatusCode start();
    [[nodiscard]] RuntimeSummary stop();

    [[nodiscard]] SandboxResult run_guarded(SandboxFn fn, void* user_ctx);
    [[nodiscard]] StatusCode dispatch_shards(std::uint64_t total_items, std::uint32_t op_id,
                                             ShardedTaskFn fn, void* user_ctx);

private:
    RuntimeConfig config_{};
    hal::TopologyInfo topology_;
    hal::TimerCalibration timer_{};
    Watchdog watchdog_;
    DeterministicScheduler scheduler_;
    std::uint64_t session_start_ns_ = 0U;
    bool active_ = false;
};

} // namespace kshar::engine
