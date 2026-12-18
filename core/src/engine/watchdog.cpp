// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/watchdog.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace kshar::engine {

namespace {

constexpr std::uint32_t kMinPollMs = 1U;
constexpr std::uint32_t kMaxPollMs = 1000U;
constexpr std::uint64_t kNsPerMs = 1'000'000ULL;

[[nodiscard]] StatusCode evaluate_bounds(const WatchdogPolicy& policy, std::uint64_t elapsed_ns,
                                         const hal::SystemTelemetrySnapshot& sample) noexcept {
    if (policy.wall_timeout_ms > 0U && (elapsed_ns / kNsPerMs) >= policy.wall_timeout_ms) {
        return StatusCode::Timeout;
    }
    if (policy.max_rss_bytes > 0U && sample.process_rss_bytes > policy.max_rss_bytes) {
        return StatusCode::MemoryLimitExceeded;
    }
    if (policy.max_temp_celsius > 0.0 && sample.temp_available &&
        sample.cpu_temp_celsius >= policy.max_temp_celsius) {
        return StatusCode::ThermalAbort;
    }
    return StatusCode::Ok;
}

} // namespace

Watchdog::Watchdog(WatchdogPolicy policy) noexcept : policy_(policy) {}

Watchdog::~Watchdog() {
    try {
        stop();
    } catch (...) {
        abort_requested_.store(true, std::memory_order_release);
    }
}

StatusCode Watchdog::start(AbortHook hook, void* user_ctx) {
    const std::uint64_t now_ns = hal::monotonic_ns();
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (running_ || monitor_thread_.joinable()) {
        return StatusCode::InvalidArgument;
    }

    abort_requested_.store(false, std::memory_order_relaxed);
    abort_reason_.store(static_cast<std::int32_t>(StatusCode::Ok), std::memory_order_relaxed);
    hook_dispatched_.store(false, std::memory_order_relaxed);

    stop_requested_ = false;
    abort_hook_ = hook;
    hook_ctx_ = user_ctx;
    start_ns_ = now_ns;
    last_elapsed_ns_ = 0U;
    peak_rss_bytes_ = 0U;
    peak_temp_celsius_ = -1.0;
    poll_count_ = 0U;
    last_sample_ = hal::SystemTelemetrySnapshot{};
    running_ = true;

    try {
        monitor_thread_ = std::thread(&Watchdog::monitor_loop, this);
    } catch (...) {
        running_ = false;
        stop_requested_ = true;
        return StatusCode::InternalError;
    }

    return StatusCode::Ok;
}

void Watchdog::stop() {
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        stop_requested_ = true;
        cv_.notify_all();
        if (monitor_thread_.joinable()) {
            to_join = std::move(monitor_thread_);
        }
        running_ = false;
    }

    if (to_join.joinable()) {
        to_join.join();
    }
}

void Watchdog::request_abort(StatusCode reason) {
    const StatusCode effective = (reason == StatusCode::Ok) ? StatusCode::InternalError : reason;
    auto expected = static_cast<std::int32_t>(StatusCode::Ok);
    if (abort_reason_.compare_exchange_strong(expected, static_cast<std::int32_t>(effective),
                                              std::memory_order_acq_rel,
                                              std::memory_order_acquire)) {
        abort_requested_.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            cv_.notify_all();
        }
        dispatch_abort_hook(effective);
    }
}

StatusCode Watchdog::check_now() {
    const std::uint64_t now_ns = hal::monotonic_ns();
    const hal::SystemTelemetrySnapshot sample = hal::sample_system_sensors();

    std::uint64_t elapsed_ns = 0U;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (start_ns_ == 0U) {
            start_ns_ = now_ns;
        }
        elapsed_ns = (now_ns >= start_ns_) ? (now_ns - start_ns_) : 0U;
        last_elapsed_ns_ = elapsed_ns;
        last_sample_ = sample;
        ++poll_count_;
        peak_rss_bytes_ = std::max(peak_rss_bytes_, sample.process_rss_bytes);
        if (sample.temp_available && sample.cpu_temp_celsius > peak_temp_celsius_) {
            peak_temp_celsius_ = sample.cpu_temp_celsius;
        }
    }

    const StatusCode breach = evaluate_bounds(policy_, elapsed_ns, sample);
    if (breach != StatusCode::Ok) {
        request_abort(breach);
    }
    return abort_reason();
}

bool Watchdog::should_abort() const noexcept {
    return abort_requested_.load(std::memory_order_acquire);
}

StatusCode Watchdog::abort_reason() const noexcept {
    return static_cast<StatusCode>(abort_reason_.load(std::memory_order_acquire));
}

const WatchdogPolicy& Watchdog::policy() const noexcept {
    return policy_;
}

WatchdogTelemetry Watchdog::snapshot() const {
    const std::uint64_t now_ns = hal::monotonic_ns();
    std::lock_guard<std::mutex> lock(state_mutex_);

    WatchdogTelemetry out{};
    out.start_ns = start_ns_;
    if (running_ && start_ns_ > 0U && now_ns >= start_ns_) {
        out.elapsed_ns = std::max(last_elapsed_ns_, now_ns - start_ns_);
    } else {
        out.elapsed_ns = last_elapsed_ns_;
    }
    out.peak_rss_bytes = peak_rss_bytes_;
    out.peak_temp_celsius = peak_temp_celsius_;
    out.poll_count = poll_count_;
    out.abort_reason = abort_reason();
    out.running = running_;
    out.last_sample = last_sample_;
    return out;
}

void Watchdog::monitor_loop() {
    const std::uint32_t interval_ms = std::clamp(policy_.poll_interval_ms, kMinPollMs, kMaxPollMs);
    const auto sleep_duration = std::chrono::milliseconds(interval_ms);

    while (true) {
        (void)check_now();

        std::unique_lock<std::mutex> lock(state_mutex_);
        if (stop_requested_ || should_abort()) {
            running_ = false;
            return;
        }
        cv_.wait_for(lock, sleep_duration,
                     [this]() { return stop_requested_ || should_abort(); });
        if (stop_requested_ || should_abort()) {
            running_ = false;
            return;
        }
    }
}

void Watchdog::dispatch_abort_hook(StatusCode reason) {
    if (hook_dispatched_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    AbortHook hook = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        hook = abort_hook_;
        ctx = hook_ctx_;
    }
    if (hook != nullptr) {
        hook(reason, ctx);
    }
}

ScopedWatchdog::ScopedWatchdog(Watchdog& watchdog, AbortHook hook, void* user_ctx)
    : watchdog_(watchdog), start_status_(watchdog.start(hook, user_ctx)) {}

ScopedWatchdog::~ScopedWatchdog() {
    try {
        watchdog_.stop();
    } catch (...) {
        std::fprintf(stderr, "kshar: scoped watchdog stop failure\n");
    }
}

} // namespace kshar::engine
