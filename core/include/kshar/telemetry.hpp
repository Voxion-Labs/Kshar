// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

namespace kshar::telemetry {

enum class EventKind : std::uint8_t {
    Invalid = 0,
    FaultInjected = 1,
    StressSample = 2,
    LatencySample = 3,
    MetricSnapshot = 4,
    WatchdogAlert = 5,
    CampaignMarker = 6,
    AnomalyDetected = 7,
};

// Fixed 64-byte cache-line-aligned event record with zero implicit struct padding.
struct alignas(kCacheLineBytes) TelemetryEvent {
    std::uint64_t timestamp_ns = 0U;
    std::uint64_t run_id = 0U;
    std::uint64_t op_id = 0U;
    std::uint64_t payload_u64 = 0U;
    double metric_value = 0.0;
    std::uint32_t worker_id = 0U;
    std::uint32_t target_id = 0U;
    std::uint32_t flags = 0U;
    EventKind kind = EventKind::Invalid;
    std::uint8_t status = 0U;
    std::uint16_t reserved = 0U;
    std::uint64_t seq = 0U;
};

static_assert(sizeof(TelemetryEvent) == kCacheLineBytes);
static_assert(alignof(TelemetryEvent) == kCacheLineBytes);
static_assert(std::is_trivially_copyable_v<TelemetryEvent>);

// Wait-free shadow-cached single-producer, single-consumer power-of-2 ring buffer.
class KSHAR_API SpscRingBuffer {
public:
    explicit SpscRingBuffer(std::size_t requested_capacity = 4096U) noexcept;
    ~SpscRingBuffer();

    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;
    SpscRingBuffer(SpscRingBuffer&&) = delete;
    SpscRingBuffer& operator=(SpscRingBuffer&&) = delete;

    [[nodiscard]] bool is_valid() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept;
    [[nodiscard]] std::size_t approximate_size() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::uint64_t dropped_count() const noexcept;

    [[nodiscard]] bool try_push(const TelemetryEvent& event) noexcept;
    [[nodiscard]] std::size_t try_push_batch(const TelemetryEvent* events,
                                             std::size_t count) noexcept;
    [[nodiscard]] bool try_pop(TelemetryEvent& out_event) noexcept;
    [[nodiscard]] std::size_t try_pop_batch(TelemetryEvent* out_events,
                                            std::size_t max_count) noexcept;

private:
    TelemetryEvent* slots_ = nullptr;
    std::size_t capacity_ = 0U;
    std::size_t mask_ = 0U;

    alignas(kCacheLineBytes) std::atomic<std::uint64_t> write_idx_{0U};
    std::uint64_t cached_read_idx_ = 0U;

    alignas(kCacheLineBytes) std::atomic<std::uint64_t> read_idx_{0U};
    std::uint64_t cached_write_idx_ = 0U;

    alignas(kCacheLineBytes) std::atomic<std::uint64_t> dropped_{0U};
};

// Bounded lock-free sequence-stamped Vyukov multi-producer, single-consumer ring buffer.
class KSHAR_API MpscRingBuffer {
public:
    struct alignas(kCacheLineBytes) Slot {
        std::atomic<std::uint64_t> sequence{0U};
        TelemetryEvent event{};
    };

    explicit MpscRingBuffer(std::size_t requested_capacity = 4096U) noexcept;
    ~MpscRingBuffer();

    MpscRingBuffer(const MpscRingBuffer&) = delete;
    MpscRingBuffer& operator=(const MpscRingBuffer&) = delete;
    MpscRingBuffer(MpscRingBuffer&&) = delete;
    MpscRingBuffer& operator=(MpscRingBuffer&&) = delete;

    [[nodiscard]] bool is_valid() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept;
    [[nodiscard]] std::size_t approximate_size() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::uint64_t dropped_count() const noexcept;

    [[nodiscard]] bool try_push(const TelemetryEvent& event) noexcept;
    [[nodiscard]] std::size_t try_push_batch(const TelemetryEvent* events,
                                             std::size_t count) noexcept;
    [[nodiscard]] bool try_pop(TelemetryEvent& out_event) noexcept;
    [[nodiscard]] std::size_t try_pop_batch(TelemetryEvent* out_events,
                                            std::size_t max_count) noexcept;

private:
    Slot* slots_ = nullptr;
    std::size_t capacity_ = 0U;
    std::size_t mask_ = 0U;

    alignas(kCacheLineBytes) std::atomic<std::uint64_t> enqueue_pos_{0U};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> dequeue_pos_{0U};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> dropped_{0U};
};

struct HdrHistogramConfig {
    std::uint64_t lowest_discernible_value = 1U;
    std::uint64_t highest_trackable_value = 60'000'000'000ULL;
    std::uint8_t significant_digits = 3U;
};

struct HdrSummary {
    std::uint64_t total_count = 0U;
    std::uint64_t min_value = 0U;
    std::uint64_t max_value = 0U;
    double mean = 0.0;
    double stddev = 0.0;
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double p99_9 = 0.0;
    double p99_99 = 0.0;
};

// Logarithmic-linear bounded High Dynamic Range histogram for tail-latency analytics.
class KSHAR_API HdrHistogram {
public:
    explicit HdrHistogram(HdrHistogramConfig config = HdrHistogramConfig{}) noexcept;

    [[nodiscard]] bool is_valid() const noexcept;
    [[nodiscard]] bool record(std::uint64_t value, std::uint64_t count = 1U) noexcept;
    [[nodiscard]] bool record_corrected(std::uint64_t value,
                                        std::uint64_t expected_interval) noexcept;
    void reset() noexcept;

    [[nodiscard]] double value_at_percentile(double percentile) const noexcept;
    [[nodiscard]] HdrSummary summarize() const noexcept;
    [[nodiscard]] StatusCode merge(const HdrHistogram& other) noexcept;

    [[nodiscard]] std::size_t bucket_count() const noexcept;
    [[nodiscard]] std::uint64_t total_count() const noexcept;
    [[nodiscard]] std::uint64_t min_value() const noexcept;
    [[nodiscard]] std::uint64_t max_value() const noexcept;
    [[nodiscard]] const HdrHistogramConfig& config() const noexcept;

private:
    HdrHistogramConfig config_{};
    bool valid_ = false;
    std::uint32_t unit_magnitude_ = 0U;
    std::uint32_t sub_bucket_half_count_magnitude_ = 0U;
    std::uint32_t sub_bucket_half_count_ = 0U;
    std::uint32_t sub_bucket_count_ = 0U;
    std::uint32_t bucket_count_ = 0U;
    std::uint64_t total_count_ = 0U;
    std::uint64_t min_value_ = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t max_value_ = 0U;
    std::vector<std::uint64_t> counts_;
};

} // namespace kshar::telemetry
