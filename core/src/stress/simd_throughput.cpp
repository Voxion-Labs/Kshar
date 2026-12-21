// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/stress.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#elif (defined(__aarch64__) || defined(_M_ARM64)) && !defined(_MSC_VER)
#include <arm_neon.h>
#endif

namespace kshar::stress {

namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000ULL;
constexpr std::size_t kSimdAlignFloats = 8U;
constexpr float kScaleDecay = 0.9995F;
constexpr float kBiasGain = 0.0005F;

struct AlignedArenaDeleter {
    void operator()(void* ptr) const noexcept {
        hal::aligned_free_bytes(ptr);
    }
};

struct alignas(kCacheLineBytes) SimdWorkerMetrics {
    std::uint64_t elem_ops = 0U;
    std::uint64_t digest = 0U;
};

[[nodiscard]] float scalar_pass(float* buf, std::size_t len, float seed_acc) noexcept {
    float acc = seed_acc;
    for (std::size_t i = 0U; i < len; ++i) {
        acc = (acc * kScaleDecay) + (buf[i] * kBiasGain);
        buf[i] = (buf[i] * kScaleDecay) + kBiasGain;
    }
    return acc;
}

#if defined(__x86_64__) || defined(_M_X64)
#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("avx2")))
#endif
[[nodiscard]] float
avx2_pass(float* buf, std::size_t len, float seed_acc) noexcept {
    const __m256 v_scale = _mm256_set1_ps(kScaleDecay);
    const __m256 v_bias = _mm256_set1_ps(kBiasGain);
    __m256 acc0 = _mm256_set1_ps(seed_acc);
    __m256 acc1 = _mm256_set1_ps(seed_acc + 0.125F);

    std::size_t i = 0U;
    for (; i + 16U <= len; i += 16U) {
        __m256 x0 = _mm256_load_ps(buf + i);
        __m256 x1 = _mm256_load_ps(buf + i + 8U);
        x0 = _mm256_add_ps(_mm256_mul_ps(x0, v_scale), v_bias);
        x1 = _mm256_add_ps(_mm256_mul_ps(x1, v_scale), v_bias);
        acc0 = _mm256_add_ps(_mm256_mul_ps(acc0, v_scale), _mm256_mul_ps(x0, v_bias));
        acc1 = _mm256_add_ps(_mm256_mul_ps(acc1, v_scale), _mm256_mul_ps(x1, v_bias));
        _mm256_store_ps(buf + i, x0);
        _mm256_store_ps(buf + i + 8U, x1);
    }
    for (; i < len; ++i) {
        buf[i] = (buf[i] * kScaleDecay) + kBiasGain;
    }

    const __m256 combined = _mm256_add_ps(acc0, acc1);
    alignas(32) float lanes[8]{};
    _mm256_store_ps(lanes, combined);
    float sum = 0.0F;
    for (const float lane : lanes) {
        sum += lane;
    }
    return sum;
}
#endif

#if (defined(__aarch64__) || defined(_M_ARM64)) && !defined(_MSC_VER)
[[nodiscard]] float neon_pass(float* buf, std::size_t len, float seed_acc) noexcept {
    const float32x4_t v_scale = vdupq_n_f32(kScaleDecay);
    const float32x4_t v_bias = vdupq_n_f32(kBiasGain);
    float32x4_t acc0 = vdupq_n_f32(seed_acc);
    float32x4_t acc1 = vdupq_n_f32(seed_acc + 0.125F);

    std::size_t i = 0U;
    for (; i + 8U <= len; i += 8U) {
        float32x4_t x0 = vld1q_f32(buf + i);
        float32x4_t x1 = vld1q_f32(buf + i + 4U);
        x0 = vaddq_f32(vmulq_f32(x0, v_scale), v_bias);
        x1 = vaddq_f32(vmulq_f32(x1, v_scale), v_bias);
        acc0 = vaddq_f32(vmulq_f32(acc0, v_scale), vmulq_f32(x0, v_bias));
        acc1 = vaddq_f32(vmulq_f32(acc1, v_scale), vmulq_f32(x1, v_bias));
        vst1q_f32(buf + i, x0);
        vst1q_f32(buf + i + 4U, x1);
    }
    for (; i < len; ++i) {
        buf[i] = (buf[i] * kScaleDecay) + kBiasGain;
    }

    const float32x4_t combined = vaddq_f32(acc0, acc1);
    float lanes[4]{};
    vst1q_f32(lanes, combined);
    return lanes[0] + lanes[1] + lanes[2] + lanes[3];
}
#endif

[[nodiscard]] float portable_vec_pass(float* buf, std::size_t len, float seed_acc) noexcept {
    float acc = seed_acc;
    for (std::size_t i = 0U; i + 8U <= len; i += 8U) {
        for (std::size_t k = 0U; k < 8U; ++k) {
            buf[i + k] = (buf[i + k] * kScaleDecay) + kBiasGain;
        }
        acc = (acc * kScaleDecay) + (buf[i] * kBiasGain);
    }
    return acc;
}

void simd_worker(std::size_t aligned_elems, bool use_avx2, bool use_neon, bool force_scalar,
                 SimdWorkerMetrics* metrics, std::uint32_t worker_id, std::uint32_t hw_cores,
                 bool pin_threads, std::uint64_t deadline_ns, std::uint64_t max_iters_per_thread,
                 engine::Watchdog* watchdog, std::atomic<std::uint64_t>* start_barrier,
                 std::uint32_t total_threads, const std::atomic<bool>* cancel_flag,
                 std::atomic<bool>* alloc_failed) {
    if (pin_threads && hw_cores > 0U) {
        static_cast<void>(hal::pin_current_thread_to_core(worker_id % hw_cores));
    }

    const std::size_t buf_bytes = aligned_elems * sizeof(float);
    std::unique_ptr<void, AlignedArenaDeleter> arena(
        hal::aligned_alloc_bytes(kCacheLineBytes, buf_bytes));
    if (!arena) {
        alloc_failed->store(true, std::memory_order_release);
        static_cast<void>(wait_stress_barrier(*start_barrier, total_threads, *cancel_flag, watchdog));
        return;
    }

    auto* buf = static_cast<float*>(arena.get());
    for (std::size_t i = 0U; i < aligned_elems; ++i) {
        buf[i] = 0.5F + (static_cast<float>((i + worker_id) & 63U) * 0.015625F);
    }

    if (!wait_stress_barrier(*start_barrier, total_threads, *cancel_flag, watchdog)) {
        return;
    }
    if (alloc_failed->load(std::memory_order_acquire)) {
        return;
    }

    std::uint64_t ops = 0U;
    float acc = 1.0F + static_cast<float>(worker_id & 7U) * 0.0625F;
    const std::uint64_t elems_u64 = static_cast<std::uint64_t>(aligned_elems);

    while (true) {
        if (cancel_flag->load(std::memory_order_acquire) ||
            (watchdog != nullptr && watchdog->should_abort())) {
            break;
        }
        if (max_iters_per_thread > 0U && ops >= max_iters_per_thread) {
            break;
        }
        if (deadline_ns > 0U && hal::monotonic_ns() >= deadline_ns) {
            break;
        }

        if (force_scalar) {
            acc = scalar_pass(buf, aligned_elems, acc);
#if defined(__x86_64__) || defined(_M_X64)
        } else if (use_avx2) {
            acc = avx2_pass(buf, aligned_elems, acc);
#endif
#if (defined(__aarch64__) || defined(_M_ARM64)) && !defined(_MSC_VER)
        } else if (use_neon) {
            acc = neon_pass(buf, aligned_elems, acc);
#endif
        } else {
            acc = portable_vec_pass(buf, aligned_elems, acc);
        }

        ops += elems_u64;
    }

    static_cast<void>(use_avx2);
    static_cast<void>(use_neon);

    metrics->elem_ops = ops;
    const std::uint32_t acc_bits = std::bit_cast<std::uint32_t>(acc);
    const std::uint32_t tail_bits = std::bit_cast<std::uint32_t>(buf[aligned_elems - 1U]);
    metrics->digest = static_cast<std::uint64_t>(acc_bits) ^
                      (static_cast<std::uint64_t>(tail_bits) << 32U);
}

} // namespace

StatusCode run_simd_throughput(const SimdThroughputSpec& spec, StressResult& out_result,
                               engine::Watchdog* watchdog) {
    out_result = StressResult{};
    out_result.kind = StressKind::SimdThroughput;

    if ((spec.common.duration_ms == 0U && spec.common.max_iterations == 0U) ||
        spec.vector_elements == 0U) {
        out_result.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }
    if (watchdog != nullptr && watchdog->should_abort()) {
        out_result.status = watchdog->abort_reason();
        out_result.aborted_by_watchdog = true;
        return out_result.status;
    }

    const std::size_t raw_elems = static_cast<std::size_t>(spec.vector_elements);
    const std::size_t aligned_elems =
        ((raw_elems + kSimdAlignFloats - 1U) / kSimdAlignFloats) * kSimdAlignFloats;
    if (aligned_elems > (std::numeric_limits<std::size_t>::max() / sizeof(float))) {
        out_result.status = StatusCode::MemoryLimitExceeded;
        return StatusCode::MemoryLimitExceeded;
    }

    const hal::TopologyInfo topo = hal::probe_topology();
    const std::uint32_t hw_cores = std::max<std::uint32_t>(topo.logical_cores, 1U);
    const std::uint32_t num_workers =
        (spec.common.threads == 0U) ? hw_cores : std::max<std::uint32_t>(spec.common.threads, 1U);
    out_result.threads_used = num_workers;

    const std::uint64_t per_thread_ops =
        (spec.common.max_iterations > 0U)
            ? std::max<std::uint64_t>(1ULL, spec.common.max_iterations / num_workers)
            : 0U;

    std::vector<SimdWorkerMetrics> metrics(num_workers);
    std::atomic<std::uint64_t> start_barrier{0U};
    std::atomic<bool> cancel_flag{false};
    std::atomic<bool> alloc_failed{false};
    std::vector<std::thread> workers;
    workers.reserve(num_workers);

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t deadline_ns =
        (spec.common.duration_ms > 0U) ? (start_ns + (spec.common.duration_ms * kNsPerMs)) : 0U;

    bool spawn_failed = false;
    for (std::uint32_t wid = 0U; wid < num_workers; ++wid) {
        try {
            workers.emplace_back(&simd_worker, aligned_elems, topo.has_avx2, topo.has_neon,
                                 spec.force_scalar, &metrics[wid], wid, hw_cores,
                                 spec.common.pin_threads, deadline_ns, per_thread_ops, watchdog,
                                 &start_barrier, num_workers, &cancel_flag, &alloc_failed);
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
    if (alloc_failed.load(std::memory_order_acquire)) {
        out_result.status = StatusCode::MemoryLimitExceeded;
        return StatusCode::MemoryLimitExceeded;
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    const std::uint64_t elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;

    std::uint64_t total_ops = 0U;
    std::uint64_t checksum = 0U;
    for (const SimdWorkerMetrics& wm : metrics) {
        total_ops += wm.elem_ops;
        checksum ^= wm.digest;
    }

    out_result.total_ops = total_ops;
    out_result.bytes_touched = total_ops * sizeof(float);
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
