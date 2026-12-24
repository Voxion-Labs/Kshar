// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"
#include "kshar/types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <thread>
#include <vector>

namespace {

using kshar::StatusCode;
using kshar::plugins::PluginDescriptor;
using kshar::plugins::PluginExecutionStats;
using kshar::plugins::PluginHostContext;
using kshar::plugins::PluginKind;
using kshar::plugins::PluginStressRequest;

constexpr std::size_t kSharedLineCounters = 8U;
constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::uint64_t kBatchOps = 64ULL;

struct ContentionPluginState {
    PluginHostContext host{};
    std::uint64_t init_ns = 0U;
};

struct alignas(kshar::kCacheLineBytes) SharedLineBank {
    std::array<std::atomic<std::uint64_t>, kSharedLineCounters> slots{};
};

StatusCode plugin_init(const PluginHostContext* host, void** out_state) {
    if (host == nullptr || out_state == nullptr ||
        host->struct_size < sizeof(PluginHostContext)) {
        return StatusCode::PluginAbiMismatch;
    }
    auto* state = new (std::nothrow) ContentionPluginState{};
    if (state == nullptr) {
        return StatusCode::MemoryLimitExceeded;
    }
    state->host = *host;
    state->init_ns = (host->monotonic_ns_fn != nullptr) ? host->monotonic_ns_fn() : 0U;
    *out_state = state;
    return StatusCode::Ok;
}

void plugin_shutdown(void* state) {
    delete static_cast<ContentionPluginState*>(state);
}

StatusCode plugin_stress_run(void* state, const PluginStressRequest* req,
                             PluginExecutionStats* out_stats) {
    auto* plugin_state = static_cast<ContentionPluginState*>(state);
    if (plugin_state == nullptr || req == nullptr || out_stats == nullptr) {
        return StatusCode::InvalidArgument;
    }
    if (req->duration_ms == 0U && req->max_iterations == 0U) {
        return StatusCode::InvalidArgument;
    }

    const auto now_ns = [plugin_state]() noexcept -> std::uint64_t {
        return (plugin_state->host.monotonic_ns_fn != nullptr)
                   ? plugin_state->host.monotonic_ns_fn()
                   : 0U;
    };

    const std::uint32_t num_threads = std::clamp<std::uint32_t>(req->threads, 1U, 16U);
    const std::uint64_t per_thread_target =
        (req->max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, req->max_iterations / num_threads)
            : 0U;

    SharedLineBank bank{};
    for (std::atomic<std::uint64_t>& cell : bank.slots) {
        cell.store(req->seed, std::memory_order_relaxed);
    }

    std::atomic<std::uint32_t> ready{0U};
    std::vector<std::uint64_t> thread_ops(num_threads, 0U);
    const std::uint64_t start_ns = now_ns();
    const std::uint64_t deadline_ns =
        (req->duration_ms > 0U && start_ns > 0U) ? (start_ns + (req->duration_ms * kNsPerMs)) : 0U;

    std::vector<std::thread> workers;
    workers.reserve(num_threads);
    for (std::uint32_t tid = 0U; tid < num_threads; ++tid) {
        workers.emplace_back([&, tid]() {
            ready.fetch_add(1U, std::memory_order_acq_rel);
            while (ready.load(std::memory_order_acquire) < num_threads) {
                std::this_thread::yield();
            }

            std::atomic<std::uint64_t>& target = bank.slots[tid % kSharedLineCounters];
            std::uint64_t ops = 0U;
            while (true) {
                if (per_thread_target > 0U && ops >= per_thread_target) {
                    break;
                }
                if (deadline_ns > 0U && now_ns() >= deadline_ns) {
                    break;
                }
                const std::uint64_t batch = (per_thread_target > 0U)
                                                ? std::min(kBatchOps, per_thread_target - ops)
                                                : kBatchOps;
                for (std::uint64_t step = 0U; step < batch; ++step) {
                    target.fetch_add(1ULL, std::memory_order_acq_rel);
                }
                ops += batch;
            }
            thread_ops[tid] = ops;
        });
    }

    for (std::thread& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }

    const std::uint64_t end_ns = now_ns();
    std::uint64_t total_ops = 0U;
    for (const std::uint64_t n : thread_ops) {
        total_ops += n;
    }

    std::array<std::uint64_t, kSharedLineCounters> snapshot{};
    for (std::size_t i = 0U; i < kSharedLineCounters; ++i) {
        snapshot[i] = bank.slots[i].load(std::memory_order_relaxed);
    }

    const std::uint64_t digest =
        (plugin_state->host.crc32c_fn != nullptr)
            ? static_cast<std::uint64_t>(
                  plugin_state->host.crc32c_fn(snapshot.data(), sizeof(snapshot)))
            : snapshot[0];

    out_stats->ops_completed = total_ops;
    out_stats->bytes_touched = total_ops * kshar::kCacheLineBytes;
    out_stats->elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_stats->digest = digest;
    out_stats->metric_value =
        (out_stats->elapsed_ns > 0U)
            ? (static_cast<double>(total_ops) / (static_cast<double>(out_stats->elapsed_ns) * 1.0e-9))
            : 0.0;
    return StatusCode::Ok;
}

const PluginDescriptor kDescriptor{
    .magic = kshar::plugins::kPluginAbiMagic,
    .struct_size = static_cast<std::uint32_t>(sizeof(PluginDescriptor)),
    .abi_major = kshar::plugins::kPluginAbiMajor,
    .abi_minor = kshar::plugins::kPluginAbiMinor,
    .kind = PluginKind::StressKernel,
    .flags = 0U,
    .reserved = 0U,
    .reserved2 = 0U,
    .plugin_id = "voxion.cache_contention_sample",
    .name = "Cache-Line Coherency Contention Sample",
    .version = "1.0.0",
    .author = "Voxion Labs",
    .init_fn = &plugin_init,
    .shutdown_fn = &plugin_shutdown,
    .fault_fn = nullptr,
    .stress_fn = &plugin_stress_run,
};

} // namespace

extern "C" KSHAR_PLUGIN_EXPORT const PluginDescriptor* kshar_plugin_entry() noexcept {
    return &kDescriptor;
}
