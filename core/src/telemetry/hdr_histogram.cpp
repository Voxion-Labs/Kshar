// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>

namespace kshar::telemetry {

namespace {

constexpr std::uint8_t kMinSignificantDigits = 1U;
constexpr std::uint8_t kMaxSignificantDigits = 4U;

[[nodiscard]] std::uint32_t sub_bucket_half_mag_for_digits(std::uint8_t digits) noexcept {
    // 2 * 10^digits single-unit resolution -> ceil(log2(2 * 10^d)) - 1 half-bucket magnitude:
    // 1 -> 4 (2^5=32 >= 20), 2 -> 7 (2^8=256 >= 200), 3 -> 10 (2^11=2048 >= 2000),
    // 4 -> 14 (2^15=32768 >= 20000).
    switch (digits) {
    case 1U:
        return 4U;
    case 2U:
        return 7U;
    case 3U:
        return 10U;
    case 4U:
        return 14U;
    default:
        return 0U;
    }
}

[[nodiscard]] std::size_t compute_counts_index(std::uint64_t value, std::uint32_t unit_magnitude,
                                               std::uint32_t sub_half_mag,
                                               std::uint32_t sub_half_count,
                                               std::uint32_t sub_count) noexcept {
    const std::uint64_t scaled = value >> unit_magnitude;
    if (scaled < static_cast<std::uint64_t>(sub_count)) {
        return static_cast<std::size_t>(scaled);
    }

    const auto width = static_cast<std::uint32_t>(std::bit_width(scaled));
    const std::uint32_t bucket_idx = width - (sub_half_mag + 1U);
    const auto sub_bucket_idx = static_cast<std::uint32_t>(scaled >> bucket_idx);
    return (static_cast<std::size_t>(bucket_idx) * static_cast<std::size_t>(sub_half_count)) +
           static_cast<std::size_t>(sub_bucket_idx);
}

struct BucketCoord {
    std::uint32_t bucket_idx = 0U;
    std::uint32_t sub_idx = 0U;
};

[[nodiscard]] BucketCoord decode_counts_index(std::size_t counts_idx, std::uint32_t sub_half_count,
                                              std::uint32_t sub_count) noexcept {
    if (counts_idx < static_cast<std::size_t>(sub_count)) {
        return BucketCoord{
            .bucket_idx = 0U,
            .sub_idx = static_cast<std::uint32_t>(counts_idx),
        };
    }
    const std::size_t shifted = counts_idx - static_cast<std::size_t>(sub_half_count);
    return BucketCoord{
        .bucket_idx =
            static_cast<std::uint32_t>(shifted / static_cast<std::size_t>(sub_half_count)),
        .sub_idx =
            sub_half_count +
            static_cast<std::uint32_t>(shifted % static_cast<std::size_t>(sub_half_count)),
    };
}

[[nodiscard]] std::uint64_t highest_equiv_for_index(std::size_t counts_idx,
                                                    std::uint32_t unit_magnitude,
                                                    std::uint32_t sub_half_count,
                                                    std::uint32_t sub_count) noexcept {
    const BucketCoord coord = decode_counts_index(counts_idx, sub_half_count, sub_count);
    const std::uint32_t total_shift = coord.bucket_idx + unit_magnitude;
    if (total_shift >= 63U) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    const std::uint64_t next_low = static_cast<std::uint64_t>(coord.sub_idx + 1U) << total_shift;
    return (next_low > 0U) ? (next_low - 1U) : 0U;
}

[[nodiscard]] std::uint64_t midpoint_for_index(std::size_t counts_idx, std::uint32_t unit_magnitude,
                                               std::uint32_t sub_half_count,
                                               std::uint32_t sub_count) noexcept {
    const BucketCoord coord = decode_counts_index(counts_idx, sub_half_count, sub_count);
    const std::uint32_t total_shift = coord.bucket_idx + unit_magnitude;
    if (total_shift >= 63U) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    const std::uint64_t low = static_cast<std::uint64_t>(coord.sub_idx) << total_shift;
    const std::uint64_t step = 1ULL << total_shift;
    return low + ((step > 1U) ? ((step - 1U) >> 1U) : 0U);
}

} // namespace

HdrHistogram::HdrHistogram(HdrHistogramConfig config) noexcept : config_(config) {
    if (config_.lowest_discernible_value == 0U ||
        config_.highest_trackable_value > (std::numeric_limits<std::uint64_t>::max() / 2U) ||
        config_.highest_trackable_value < (2U * config_.lowest_discernible_value) ||
        config_.significant_digits < kMinSignificantDigits ||
        config_.significant_digits > kMaxSignificantDigits) {
        return;
    }

    unit_magnitude_ =
        static_cast<std::uint32_t>(std::bit_width(config_.lowest_discernible_value)) - 1U;
    sub_bucket_half_count_magnitude_ = sub_bucket_half_mag_for_digits(config_.significant_digits);
    sub_bucket_half_count_ = 1U << sub_bucket_half_count_magnitude_;
    sub_bucket_count_ = sub_bucket_half_count_ * 2U;

    const std::uint64_t max_scaled = config_.highest_trackable_value >> unit_magnitude_;
    const std::uint32_t max_width = (max_scaled > 0U) ? static_cast<std::uint32_t>(std::bit_width(max_scaled)) : 1U;
    const std::uint32_t max_bucket =
        (max_width > (sub_bucket_half_count_magnitude_ + 1U))
            ? (max_width - (sub_bucket_half_count_magnitude_ + 1U))
            : 0U;
    bucket_count_ = max_bucket + 1U;

    const std::size_t total_slots =
        (static_cast<std::size_t>(bucket_count_) + 1U) *
        static_cast<std::size_t>(sub_bucket_half_count_);

    try {
        counts_.assign(total_slots, 0ULL);
    } catch (const std::bad_alloc&) {
        counts_.clear();
        return;
    }

    valid_ = true;
}

bool HdrHistogram::is_valid() const noexcept {
    return valid_ && !counts_.empty();
}

bool HdrHistogram::record(std::uint64_t value, std::uint64_t count) noexcept {
    if (!is_valid() || count == 0U || value > config_.highest_trackable_value) {
        return false;
    }

    const std::size_t idx = compute_counts_index(
        value, unit_magnitude_, sub_bucket_half_count_magnitude_, sub_bucket_half_count_,
        sub_bucket_count_);
    if (idx >= counts_.size()) {
        return false;
    }

    counts_[idx] += count;
    total_count_ += count;
    min_value_ = std::min(min_value_, value);
    max_value_ = std::max(max_value_, value);
    return true;
}

bool HdrHistogram::record_corrected(std::uint64_t value,
                                    std::uint64_t expected_interval) noexcept {
    if (!record(value, 1U)) {
        return false;
    }
    if (expected_interval == 0U || value <= expected_interval) {
        return true;
    }

    // Backfill omitted periodic samples when a stall exceeds expected_interval.
    std::uint64_t missing = value - expected_interval;
    while (missing >= expected_interval) {
        if (!record(missing, 1U)) {
            return false;
        }
        missing -= expected_interval;
    }
    return true;
}

void HdrHistogram::reset() noexcept {
    std::fill(counts_.begin(), counts_.end(), 0ULL);
    total_count_ = 0U;
    min_value_ = std::numeric_limits<std::uint64_t>::max();
    max_value_ = 0U;
}

double HdrHistogram::value_at_percentile(double percentile) const noexcept {
    if (!is_valid() || total_count_ == 0U) {
        return 0.0;
    }
    if (percentile <= 0.0) {
        return static_cast<double>(min_value_);
    }
    if (percentile >= 100.0) {
        return static_cast<double>(max_value_);
    }

    const double requested_pos = (percentile / 100.0) * static_cast<double>(total_count_);
    const auto target_rank = std::max<std::uint64_t>(
        1ULL, static_cast<std::uint64_t>(std::ceil(requested_pos)));

    std::uint64_t running = 0U;
    for (std::size_t idx = 0U; idx < counts_.size(); ++idx) {
        const std::uint64_t c = counts_[idx];
        if (c == 0U) {
            continue;
        }
        running += c;
        if (running >= target_rank) {
            const std::uint64_t equiv = highest_equiv_for_index(
                idx, unit_magnitude_, sub_bucket_half_count_, sub_bucket_count_);
            const std::uint64_t clamped = std::clamp(equiv, min_value_, max_value_);
            return static_cast<double>(clamped);
        }
    }

    return static_cast<double>(max_value_);
}

HdrSummary HdrHistogram::summarize() const noexcept {
    HdrSummary summary{};
    if (!is_valid() || total_count_ == 0U) {
        return summary;
    }

    summary.total_count = total_count_;
    summary.min_value = min_value_;
    summary.max_value = max_value_;

    double weighted_sum = 0.0;
    for (std::size_t idx = 0U; idx < counts_.size(); ++idx) {
        const std::uint64_t c = counts_[idx];
        if (c == 0U) {
            continue;
        }
        const std::uint64_t mid = std::clamp(
            midpoint_for_index(idx, unit_magnitude_, sub_bucket_half_count_, sub_bucket_count_),
            min_value_, max_value_);
        weighted_sum += static_cast<double>(mid) * static_cast<double>(c);
    }

    const double mean = weighted_sum / static_cast<double>(total_count_);
    double variance_acc = 0.0;
    for (std::size_t idx = 0U; idx < counts_.size(); ++idx) {
        const std::uint64_t c = counts_[idx];
        if (c == 0U) {
            continue;
        }
        const std::uint64_t mid = std::clamp(
            midpoint_for_index(idx, unit_magnitude_, sub_bucket_half_count_, sub_bucket_count_),
            min_value_, max_value_);
        const double diff = static_cast<double>(mid) - mean;
        variance_acc += (diff * diff) * static_cast<double>(c);
    }

    summary.mean = mean;
    summary.stddev = std::sqrt(variance_acc / static_cast<double>(total_count_));
    summary.p50 = value_at_percentile(50.0);
    summary.p95 = value_at_percentile(95.0);
    summary.p99 = value_at_percentile(99.0);
    summary.p99_9 = value_at_percentile(99.9);
    summary.p99_99 = value_at_percentile(99.99);
    return summary;
}

StatusCode HdrHistogram::merge(const HdrHistogram& other) noexcept {
    if (!is_valid() || !other.is_valid()) {
        return StatusCode::InvalidArgument;
    }
    if (counts_.size() != other.counts_.size() || unit_magnitude_ != other.unit_magnitude_ ||
        sub_bucket_half_count_ != other.sub_bucket_half_count_) {
        return StatusCode::InvalidArgument;
    }
    if (other.total_count_ == 0U) {
        return StatusCode::Ok;
    }

    for (std::size_t idx = 0U; idx < counts_.size(); ++idx) {
        counts_[idx] += other.counts_[idx];
    }
    total_count_ += other.total_count_;
    min_value_ = std::min(min_value_, other.min_value_);
    max_value_ = std::max(max_value_, other.max_value_);
    return StatusCode::Ok;
}

std::size_t HdrHistogram::bucket_count() const noexcept {
    return bucket_count_;
}

std::uint64_t HdrHistogram::total_count() const noexcept {
    return total_count_;
}

std::uint64_t HdrHistogram::min_value() const noexcept {
    return (total_count_ > 0U) ? min_value_ : 0U;
}

std::uint64_t HdrHistogram::max_value() const noexcept {
    return max_value_;
}

const HdrHistogramConfig& HdrHistogram::config() const noexcept {
    return config_;
}

} // namespace kshar::telemetry
