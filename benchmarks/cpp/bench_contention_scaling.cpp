// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"
#include "kshar/types.hpp"
#include "kshar/watchdog.hpp"

#include "bench_common.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

using kshar::DeterministicRng;
using kshar::StatusCode;
using kshar::bench::CommonBenchOptions;
using kshar::engine::DeterministicScheduler;
using kshar::engine::SchedulerConfig;
using kshar::engine::Watchdog;
using kshar::stress::ContentionPrimitive;
using kshar::stress::FalseSharingSpec;
using kshar::stress::LockContentionSpec;
using kshar::stress::StressCommonConfig;
using kshar::stress::StressResult;

void emit_scaling_row(std::string_view kernel, std::uint32_t threads, const StressResult& res,
                      double baseline_ops_per_sec, bool json_mode) noexcept {
    const double speedup =
        (baseline_ops_per_sec > 0.0) ? (res.ops_per_sec / baseline_ops_per_sec) : 1.0;
    const double efficiency =
        (threads > 0U) ? (speedup / static_cast<double>(threads)) : 0.0;
    if (json_mode) {
        std::printf(
            "{\"kernel\":\"%.*s\",\"threads\":%u,\"ops\":%llu,\"elapsed_ns\":%llu,"
            "\"ops_per_sec\":%.2f,\"ns_per_op\":%.2f,\"speedup\":%.3f,\"efficiency\":%.3f,"
            "\"checksum\":%llu}\n",
            static_cast<int>(kernel.size()), kernel.data(), res.threads_used,
            static_cast<unsigned long long>(res.total_ops),
            static_cast<unsigned long long>(res.elapsed_ns), res.ops_per_sec, res.ns_per_op,
            speedup, efficiency, static_cast<unsigned long long>(res.checksum));
    } else {
        std::printf("kernel=%-26.*s thr=%-2u ops/s=%12.1f ns/op=%7.2f speedup=%5.2fx "
                    "eff=%5.1f%% csum=%llu\n",
                    static_cast<int>(kernel.size()), kernel.data(), res.threads_used,
                    res.ops_per_sec, res.ns_per_op, speedup, efficiency * 100.0,
                    static_cast<unsigned long long>(res.checksum));
    }
}

[[nodiscard]] std::vector<std::uint32_t> build_thread_ladder(std::uint32_t max_threads) {
    std::vector<std::uint32_t> ladder;
    for (std::uint32_t t = 1U; t < max_threads; t *= 2U) {
        ladder.push_back(t);
    }
    if (ladder.empty() || ladder.back() != max_threads) {
        ladder.push_back(max_threads);
    }
    return ladder;
}

void bench_false_sharing_matrix(const std::vector<std::uint32_t>& thread_ladder,
                                const CommonBenchOptions& opts) {
    double unpadded_base = 0.0;
    double padded_base = 0.0;

    for (const std::uint32_t threads : thread_ladder) {
        FalseSharingSpec unpadded{};
        unpadded.common.threads = threads;
        unpadded.common.duration_ms = opts.duration_ms;
        unpadded.common.max_iterations = opts.iterations * 1024U;
        unpadded.common.pin_threads = opts.pin_threads;
        unpadded.common.seed = opts.seed;
        unpadded.padded_baseline = false;
        unpadded.stride_bytes = 8U;

        StressResult res_unpadded{};
        if (kshar::stress::run_false_sharing(unpadded, res_unpadded) == StatusCode::Ok) {
            if (threads == 1U) {
                unpadded_base = res_unpadded.ops_per_sec;
            }
            emit_scaling_row("false_sharing_contended", threads, res_unpadded, unpadded_base,
                             opts.json_output);
        }

        FalseSharingSpec padded = unpadded;
        padded.padded_baseline = true;
        padded.stride_bytes = 64U;

        StressResult res_padded{};
        if (kshar::stress::run_false_sharing(padded, res_padded) == StatusCode::Ok) {
            if (threads == 1U) {
                padded_base = res_padded.ops_per_sec;
            }
            emit_scaling_row("false_sharing_padded_64b", threads, res_padded, padded_base,
                             opts.json_output);
        }
    }
}

void bench_lock_primitives(const std::vector<std::uint32_t>& thread_ladder,
                           const CommonBenchOptions& opts) {
    struct PrimitiveMeta {
        ContentionPrimitive prim = ContentionPrimitive::StdMutex;
        const char* label = "std_mutex";
    };
    constexpr std::array<PrimitiveMeta, 3> kPrims{{
        {ContentionPrimitive::StdMutex, "lock_std_mutex"},
        {ContentionPrimitive::SpinLockTtas, "lock_spin_ttas"},
        {ContentionPrimitive::AtomicCas, "lock_atomic_cas"},
    }};

    for (const PrimitiveMeta& p : kPrims) {
        double base_ops = 0.0;
        for (const std::uint32_t threads : thread_ladder) {
            LockContentionSpec spec{};
            spec.common.threads = threads;
            spec.common.duration_ms = opts.duration_ms;
            spec.common.max_iterations = opts.iterations * 512U;
            spec.common.pin_threads = opts.pin_threads;
            spec.common.seed = opts.seed + static_cast<std::uint64_t>(p.prim);
            spec.primitive = p.prim;
            spec.critical_section_work = 16U;

            StressResult res{};
            if (kshar::stress::run_lock_contention(spec, res) == StatusCode::Ok) {
                if (threads == 1U) {
                    base_ops = res.ops_per_sec;
                }
                emit_scaling_row(p.label, threads, res, base_ops, opts.json_output);
            }
        }
    }
}

struct SchedulerBenchContext {
    std::vector<std::uint64_t>* acc_out = nullptr;
};

StatusCode scheduler_work_shard(std::uint32_t /*worker_id*/, std::uint64_t item_begin,
                                std::uint64_t item_end, DeterministicRng& rng,
                                const Watchdog* /*watchdog*/, void* user_ctx) {
    auto* ctx = static_cast<SchedulerBenchContext*>(user_ctx);
    std::uint64_t mix = 0ULL;
    for (std::uint64_t i = item_begin; i < item_end; ++i) {
        mix ^= rng.next_u64() + (i * 0x9E3779B97F4A7C15ULL);
    }
    if (ctx != nullptr && ctx->acc_out != nullptr && item_begin < ctx->acc_out->size()) {
        (*ctx->acc_out)[static_cast<std::size_t>(item_begin)] = mix;
    }
    return StatusCode::Ok;
}

void bench_scheduler_scaling(const std::vector<std::uint32_t>& thread_ladder,
                             const CommonBenchOptions& opts) {
    double base_items_sec = 0.0;
    const std::uint64_t total_items = std::max<std::uint64_t>(opts.elements, 4096ULL);

    for (const std::uint32_t threads : thread_ladder) {
        SchedulerConfig cfg{};
        cfg.num_workers = threads;
        cfg.pin_threads = opts.pin_threads;
        cfg.campaign_seed = opts.seed;
        cfg.run_id = 11U;

        DeterministicScheduler sched(cfg);
        std::vector<std::uint64_t> scratch(static_cast<std::size_t>(total_items), 0ULL);
        SchedulerBenchContext ctx{&scratch};

        const std::uint64_t t0 = kshar::hal::monotonic_ns();
        for (std::size_t iter = 0U; iter < opts.iterations; ++iter) {
            const StatusCode rc = sched.parallel_for_shards(
                total_items, static_cast<std::uint32_t>(iter), &scheduler_work_shard, &ctx);
            if (rc != StatusCode::Ok) {
                break;
            }
        }
        const std::uint64_t t1 = kshar::hal::monotonic_ns();
        const std::uint64_t elapsed_ns =
            std::max<std::uint64_t>(1U, (t1 >= t0) ? (t1 - t0) : 1U);
        const double total_ops =
            static_cast<double>(total_items) * static_cast<double>(opts.iterations);
        const double ops_per_sec = total_ops / (static_cast<double>(elapsed_ns) * 1.0e-9);
        if (threads == 1U) {
            base_items_sec = ops_per_sec;
        }

        StressResult synthetic{};
        synthetic.threads_used = sched.worker_count();
        synthetic.total_ops = total_items * static_cast<std::uint64_t>(opts.iterations);
        synthetic.elapsed_ns = elapsed_ns;
        synthetic.ops_per_sec = ops_per_sec;
        synthetic.ns_per_op = static_cast<double>(elapsed_ns) / std::max(1.0, total_ops);
        synthetic.checksum = scratch.empty() ? 0ULL : scratch[0];

        emit_scaling_row("scheduler_sharded_for", threads, synthetic, base_items_sec,
                         opts.json_output);
    }
}

} // namespace

int main(int argc, char** argv) {
    CommonBenchOptions opts{};
    if (!kshar::bench::parse_common_flags(
            argc, argv, "Kshar C++20 Multi-Thread Contention and Scheduler Scaling", opts)) {
        return 1;
    }
    if (opts.help_requested) {
        kshar::bench::print_common_usage(
            (argc > 0) ? argv[0] : nullptr,
            "Kshar C++20 Multi-Thread Contention and Scheduler Scaling");
        return 0;
    }

    const kshar::hal::TopologyInfo topo = kshar::hal::probe_topology();
    const kshar::hal::TimerCalibration cal = kshar::hal::timer_calibration();
    kshar::bench::print_host_banner("bench_contention_scaling", topo, cal);

    const std::uint32_t max_t =
        std::min<std::uint32_t>(opts.max_threads, std::max<std::uint32_t>(1U, topo.logical_cores));
    const std::vector<std::uint32_t> ladder = build_thread_ladder(max_t);

    bench_false_sharing_matrix(ladder, opts);
    bench_lock_primitives(ladder, opts);
    bench_scheduler_scaling(ladder, opts);
    return 0;
}
