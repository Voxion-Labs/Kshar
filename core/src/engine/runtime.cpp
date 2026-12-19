// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/watchdog.hpp"

#include <cstdint>
#include <cstdio>

namespace kshar::engine {

namespace {

[[nodiscard]] SchedulerConfig make_scheduler_config(const RuntimeConfig& config) noexcept {
    return SchedulerConfig{
        .num_workers = config.worker_threads,
        .pin_threads = config.pin_threads,
        .campaign_seed = config.campaign_seed,
        .run_id = config.run_id,
    };
}

} // namespace

RuntimeSession::RuntimeSession(RuntimeConfig config)
    : config_(config), watchdog_(config.watchdog), scheduler_(make_scheduler_config(config)) {
    topology_ = hal::probe_topology();
    timer_ = hal::timer_calibration();
}

RuntimeSession::~RuntimeSession() {
    if (active_) {
        try {
            static_cast<void>(stop());
        } catch (...) {
            active_ = false;
            std::fprintf(stderr, "kshar: runtime session teardown failure\n");
        }
    }
}

const RuntimeConfig& RuntimeSession::config() const noexcept {
    return config_;
}

const hal::TopologyInfo& RuntimeSession::topology() const noexcept {
    return topology_;
}

const hal::TimerCalibration& RuntimeSession::timer_calibration() const noexcept {
    return timer_;
}

Watchdog& RuntimeSession::watchdog() noexcept {
    return watchdog_;
}

DeterministicScheduler& RuntimeSession::scheduler() noexcept {
    return scheduler_;
}

DeterministicRng RuntimeSession::make_rng(std::uint32_t worker_id,
                                          std::uint32_t op_id) const noexcept {
    return DeterministicRng(SeedKey{config_.campaign_seed, config_.run_id, worker_id, op_id});
}

StatusCode RuntimeSession::start() {
    if (active_) {
        return StatusCode::InvalidArgument;
    }

    session_start_ns_ = hal::monotonic_ns();
    const StatusCode rc = watchdog_.start();
    if (rc != StatusCode::Ok) {
        return rc;
    }
    active_ = true;
    return StatusCode::Ok;
}

RuntimeSummary RuntimeSession::stop() {
    RuntimeSummary summary{};
    summary.topology = topology_;
    summary.timer = timer_;

    if (active_) {
        watchdog_.stop();
        active_ = false;
        const std::uint64_t now_ns = hal::monotonic_ns();
        summary.total_elapsed_ns =
            (now_ns >= session_start_ns_) ? (now_ns - session_start_ns_) : 0U;
    }

    summary.watchdog = watchdog_.snapshot();
    summary.status = summary.watchdog.abort_reason;
    return summary;
}

SandboxResult RuntimeSession::run_guarded(SandboxFn fn, void* user_ctx) {
    SandboxResult result{};
    if (fn == nullptr) {
        result.status = StatusCode::InvalidArgument;
        return result;
    }
    if (watchdog_.should_abort()) {
        result.status = watchdog_.abort_reason();
        return result;
    }
    if (!config_.enable_sandbox) {
        result.status = fn(user_ctx);
        return result;
    }
    return execute_sandboxed(fn, user_ctx);
}

StatusCode RuntimeSession::dispatch_shards(std::uint64_t total_items, std::uint32_t op_id,
                                           ShardedTaskFn fn, void* user_ctx) {
    return scheduler_.parallel_for_shards(total_items, op_id, fn, user_ctx, &watchdog_);
}

} // namespace kshar::engine
