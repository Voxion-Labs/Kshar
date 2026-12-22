// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

int test_telemetry_event_layout() {
    using kshar::telemetry::EventKind;
    using kshar::telemetry::TelemetryEvent;

    static_assert(sizeof(TelemetryEvent) == kshar::kCacheLineBytes);
    static_assert(alignof(TelemetryEvent) == kshar::kCacheLineBytes);

    TelemetryEvent ev{};
    ev.timestamp_ns = 123456ULL;
    ev.run_id = 7ULL;
    ev.op_id = 42ULL;
    ev.payload_u64 = 0xDEADBEEFULL;
    ev.metric_value = 3.5;
    ev.worker_id = 1U;
    ev.target_id = 2U;
    ev.flags = 0x10U;
    ev.kind = EventKind::LatencySample;
    ev.status = static_cast<std::uint8_t>(kshar::StatusCode::Ok);
    ev.seq = 99ULL;

    KSHAR_CHECK(ev.kind == EventKind::LatencySample);
    KSHAR_CHECK(ev.seq == 99ULL);
    return 0;
}

int test_spsc_single_and_multithreaded() {
    using kshar::telemetry::EventKind;
    using kshar::telemetry::SpscRingBuffer;
    using kshar::telemetry::TelemetryEvent;

    SpscRingBuffer invalid_rb(0U);
    KSHAR_CHECK(!invalid_rb.is_valid());
    TelemetryEvent scratch{};
    KSHAR_CHECK(!invalid_rb.try_push(scratch));
    KSHAR_CHECK(!invalid_rb.try_pop(scratch));

    SpscRingBuffer small_rb(5U);
    KSHAR_CHECK(small_rb.is_valid());
    KSHAR_CHECK(small_rb.capacity() == 8U);
    KSHAR_CHECK(small_rb.empty());

    std::array<TelemetryEvent, 10> batch_in{};
    for (std::size_t i = 0U; i < batch_in.size(); ++i) {
        batch_in[i].kind = EventKind::FaultInjected;
        batch_in[i].seq = static_cast<std::uint64_t>(i + 1U);
    }
    const std::size_t pushed = small_rb.try_push_batch(batch_in.data(), batch_in.size());
    KSHAR_CHECK(pushed == 8U);
    KSHAR_CHECK(small_rb.dropped_count() == 2U);
    KSHAR_CHECK(!small_rb.try_push(batch_in[0]));
    KSHAR_CHECK(small_rb.dropped_count() == 3U);

    std::array<TelemetryEvent, 8> batch_out{};
    const std::size_t popped = small_rb.try_pop_batch(batch_out.data(), batch_out.size());
    KSHAR_CHECK(popped == 8U);
    KSHAR_CHECK(small_rb.empty());
    for (std::size_t i = 0U; i < 8U; ++i) {
        KSHAR_CHECK(batch_out[i].seq == static_cast<std::uint64_t>(i + 1U));
    }

    // Concurrent wait-free SPSC transfer across wrap-around generations.
    constexpr std::uint64_t kTotalEvents = 80'000ULL;
    SpscRingBuffer conc_rb(1024U);
    std::atomic<bool> producer_done{false};

    std::thread producer([&]() {
        for (std::uint64_t i = 0U; i < kTotalEvents; ++i) {
            TelemetryEvent ev{};
            ev.kind = EventKind::LatencySample;
            ev.seq = i;
            ev.payload_u64 = i * 17ULL + 3ULL;
            while (!conc_rb.try_push(ev)) {
                std::this_thread::yield();
            }
        }
        producer_done.store(true, std::memory_order_release);
    });

    std::uint64_t expected_seq = 0U;
    TelemetryEvent recv{};
    while (expected_seq < kTotalEvents) {
        if (conc_rb.try_pop(recv)) {
            if (recv.seq != expected_seq || recv.payload_u64 != (expected_seq * 17ULL + 3ULL)) {
                producer.join();
                return 1;
            }
            ++expected_seq;
        } else if (producer_done.load(std::memory_order_acquire) && conc_rb.empty()) {
            break;
        } else {
            std::this_thread::yield();
        }
    }

    producer.join();
    KSHAR_CHECK(expected_seq == kTotalEvents);
    KSHAR_CHECK(conc_rb.empty());
    return 0;
}

int test_mpsc_concurrent() {
    using kshar::telemetry::EventKind;
    using kshar::telemetry::MpscRingBuffer;
    using kshar::telemetry::TelemetryEvent;

    MpscRingBuffer mpsc_zero(0U);
    KSHAR_CHECK(!mpsc_zero.is_valid());

    constexpr std::uint32_t kNumProducers = 4U;
    constexpr std::uint64_t kPerProducer = 15'000ULL;
    MpscRingBuffer rb(1024U);
    KSHAR_CHECK(rb.is_valid());
    KSHAR_CHECK(rb.capacity() == 1024U);

    std::vector<std::uint64_t> next_expected_seq(kNumProducers, 0ULL);
    std::atomic<std::uint32_t> finished_producers{0U};

    std::vector<std::thread> producers;
    producers.reserve(kNumProducers);
    for (std::uint32_t pid = 0U; pid < kNumProducers; ++pid) {
        producers.emplace_back([&, pid]() {
            for (std::uint64_t seq = 0U; seq < kPerProducer; ++seq) {
                TelemetryEvent ev{};
                ev.kind = EventKind::StressSample;
                ev.worker_id = pid;
                ev.seq = seq;
                ev.payload_u64 = (static_cast<std::uint64_t>(pid) << 32U) ^ seq;
                while (!rb.try_push(ev)) {
                    std::this_thread::yield();
                }
            }
            finished_producers.fetch_add(1U, std::memory_order_release);
        });
    }

    std::uint64_t total_popped = 0U;
    const std::uint64_t expected_total = static_cast<std::uint64_t>(kNumProducers) * kPerProducer;
    TelemetryEvent recv{};
    while (total_popped < expected_total) {
        if (rb.try_pop(recv)) {
            const std::uint64_t expected_payload =
                (static_cast<std::uint64_t>(recv.worker_id) << 32U) ^ recv.seq;
            if (recv.worker_id >= kNumProducers ||
                recv.seq != next_expected_seq[recv.worker_id] ||
                recv.payload_u64 != expected_payload) {
                for (std::thread& t : producers) {
                    t.join();
                }
                return 1;
            }
            ++next_expected_seq[recv.worker_id];
            ++total_popped;
        } else if (finished_producers.load(std::memory_order_acquire) == kNumProducers &&
                   rb.empty()) {
            break;
        } else {
            std::this_thread::yield();
        }
    }

    for (std::thread& t : producers) {
        t.join();
    }

    KSHAR_CHECK(total_popped == expected_total);
    for (std::uint32_t pid = 0U; pid < kNumProducers; ++pid) {
        KSHAR_CHECK(next_expected_seq[pid] == kPerProducer);
    }
    KSHAR_CHECK(rb.empty());
    return 0;
}

int test_hdr_histogram() {
    using kshar::StatusCode;
    using kshar::telemetry::HdrHistogram;
    using kshar::telemetry::HdrHistogramConfig;
    using kshar::telemetry::HdrSummary;

    HdrHistogram bad_low(HdrHistogramConfig{0U, 1000U, 3U});
    KSHAR_CHECK(!bad_low.is_valid());

    HdrHistogram bad_range(HdrHistogramConfig{100U, 150U, 3U});
    KSHAR_CHECK(!bad_range.is_valid());

    HdrHistogram bad_digits(HdrHistogramConfig{1U, 10000U, 5U});
    KSHAR_CHECK(!bad_digits.is_valid());

    HdrHistogram hist(HdrHistogramConfig{1U, 1'000'000ULL, 3U});
    KSHAR_CHECK(hist.is_valid());
    KSHAR_CHECK(!hist.record(1'000'001ULL));
    KSHAR_CHECK(!hist.record(10ULL, 0U));

    for (std::uint64_t v = 1U; v <= 10'000ULL; ++v) {
        KSHAR_CHECK(hist.record(v));
    }

    const HdrSummary sum = hist.summarize();
    KSHAR_CHECK(sum.total_count == 10'000ULL);
    KSHAR_CHECK(sum.min_value == 1ULL);
    KSHAR_CHECK(sum.max_value == 10'000ULL);
    KSHAR_CHECK(std::abs(sum.p50 - 5000.0) <= 50.0);
    KSHAR_CHECK(std::abs(sum.p95 - 9500.0) <= 50.0);
    KSHAR_CHECK(std::abs(sum.p99 - 9900.0) <= 50.0);
    KSHAR_CHECK(sum.p50 <= sum.p95 && sum.p95 <= sum.p99 && sum.p99 <= sum.p99_9 &&
                sum.p99_9 <= sum.p99_99);
    KSHAR_CHECK(std::abs(sum.mean - 5000.5) <= 25.0);
    KSHAR_CHECK(sum.stddev > 2800.0 && sum.stddev < 2950.0);

    // Coordinated omission backfill test: 1000 with expected interval 250 -> 1000, 750, 500, 250.
    HdrHistogram co_hist(HdrHistogramConfig{1U, 100'000ULL, 3U});
    KSHAR_CHECK(co_hist.record_corrected(1000ULL, 250ULL));
    KSHAR_CHECK(co_hist.total_count() == 4ULL);
    KSHAR_CHECK(co_hist.min_value() == 250ULL);
    KSHAR_CHECK(co_hist.max_value() == 1000ULL);

    // Merge and reset test.
    HdrHistogram clone_hist(HdrHistogramConfig{1U, 100'000ULL, 3U});
    KSHAR_CHECK(clone_hist.record(500ULL, 2ULL));
    KSHAR_CHECK(co_hist.merge(clone_hist) == StatusCode::Ok);
    KSHAR_CHECK(co_hist.total_count() == 6ULL);
    KSHAR_CHECK(co_hist.merge(hist) == StatusCode::InvalidArgument);

    co_hist.reset();
    KSHAR_CHECK(co_hist.total_count() == 0U);
    KSHAR_CHECK(co_hist.min_value() == 0U);
    KSHAR_CHECK(co_hist.max_value() == 0U);
    return 0;
}

} // namespace

int main() {
    if (test_telemetry_event_layout() != 0) {
        return 1;
    }
    if (test_spsc_single_and_multithreaded() != 0) {
        return 1;
    }
    if (test_mpsc_concurrent() != 0) {
        return 1;
    }
    if (test_hdr_histogram() != 0) {
        return 1;
    }
    return 0;
}
