// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/telemetry.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>

namespace kshar::telemetry {

namespace {

[[nodiscard]] std::size_t normalize_ring_capacity(std::size_t requested,
                                                  std::size_t slot_bytes) noexcept {
    if (requested == 0U || slot_bytes == 0U) {
        return 0U;
    }

    const std::size_t clamped_req = std::max<std::size_t>(requested, 2U);
    const std::size_t max_by_bytes = std::numeric_limits<std::size_t>::max() / slot_bytes;
    const std::size_t highest_pow2 =
        std::size_t{1U} << (std::numeric_limits<std::size_t>::digits - 1);
    if (clamped_req > highest_pow2 || clamped_req > max_by_bytes) {
        return 0U;
    }

    const std::size_t pow2 = std::bit_ceil(clamped_req);
    if (pow2 > max_by_bytes) {
        return 0U;
    }
    return pow2;
}

} // namespace

SpscRingBuffer::SpscRingBuffer(std::size_t requested_capacity) noexcept {
    const std::size_t cap = normalize_ring_capacity(requested_capacity, sizeof(TelemetryEvent));
    if (cap == 0U) {
        return;
    }

    void* raw = hal::aligned_alloc_bytes(kCacheLineBytes, cap * sizeof(TelemetryEvent));
    if (raw == nullptr) {
        return;
    }

    slots_ = static_cast<TelemetryEvent*>(raw);
    for (std::size_t i = 0U; i < cap; ++i) {
        std::construct_at(&slots_[i]);
    }
    capacity_ = cap;
    mask_ = cap - 1U;
}

SpscRingBuffer::~SpscRingBuffer() {
    if (slots_ != nullptr) {
        std::destroy_n(slots_, capacity_);
        hal::aligned_free_bytes(slots_);
        slots_ = nullptr;
    }
    capacity_ = 0U;
    mask_ = 0U;
}

bool SpscRingBuffer::is_valid() const noexcept {
    return slots_ != nullptr && capacity_ >= 2U;
}

std::size_t SpscRingBuffer::capacity() const noexcept {
    return capacity_;
}

std::size_t SpscRingBuffer::approximate_size() const noexcept {
    const std::uint64_t w = write_idx_.load(std::memory_order_acquire);
    const std::uint64_t r = read_idx_.load(std::memory_order_acquire);
    return (w >= r) ? static_cast<std::size_t>(w - r) : 0U;
}

bool SpscRingBuffer::empty() const noexcept {
    return approximate_size() == 0U;
}

std::uint64_t SpscRingBuffer::dropped_count() const noexcept {
    return dropped_.load(std::memory_order_relaxed);
}

bool SpscRingBuffer::try_push(const TelemetryEvent& event) noexcept {
    if (!is_valid()) {
        return false;
    }

    const std::uint64_t w = write_idx_.load(std::memory_order_relaxed);
    const auto cap_u64 = static_cast<std::uint64_t>(capacity_);
    if (w - cached_read_idx_ == cap_u64) {
        cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
        if (w - cached_read_idx_ == cap_u64) {
            dropped_.fetch_add(1U, std::memory_order_relaxed);
            return false;
        }
    }

    slots_[static_cast<std::size_t>(w) & mask_] = event;
    write_idx_.store(w + 1U, std::memory_order_release);
    return true;
}

std::size_t SpscRingBuffer::try_push_batch(const TelemetryEvent* events,
                                           std::size_t count) noexcept {
    if (!is_valid() || events == nullptr || count == 0U) {
        return 0U;
    }

    const std::uint64_t w = write_idx_.load(std::memory_order_relaxed);
    const auto cap_u64 = static_cast<std::uint64_t>(capacity_);
    std::uint64_t avail = cap_u64 - (w - cached_read_idx_);
    if (avail == 0U) {
        cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
        avail = cap_u64 - (w - cached_read_idx_);
    }

    const std::size_t to_push =
        std::min<std::size_t>(count, static_cast<std::size_t>(avail));
    if (to_push < count) {
        dropped_.fetch_add(static_cast<std::uint64_t>(count - to_push), std::memory_order_relaxed);
    }
    if (to_push == 0U) {
        return 0U;
    }

    for (std::size_t i = 0U; i < to_push; ++i) {
        slots_[static_cast<std::size_t>(w + i) & mask_] = events[i];
    }
    write_idx_.store(w + static_cast<std::uint64_t>(to_push), std::memory_order_release);
    return to_push;
}

bool SpscRingBuffer::try_pop(TelemetryEvent& out_event) noexcept {
    if (!is_valid()) {
        return false;
    }

    const std::uint64_t r = read_idx_.load(std::memory_order_relaxed);
    if (r == cached_write_idx_) {
        cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
        if (r == cached_write_idx_) {
            return false;
        }
    }

    out_event = slots_[static_cast<std::size_t>(r) & mask_];
    read_idx_.store(r + 1U, std::memory_order_release);
    return true;
}

std::size_t SpscRingBuffer::try_pop_batch(TelemetryEvent* out_events,
                                          std::size_t max_count) noexcept {
    if (!is_valid() || out_events == nullptr || max_count == 0U) {
        return 0U;
    }

    const std::uint64_t r = read_idx_.load(std::memory_order_relaxed);
    std::uint64_t avail = cached_write_idx_ - r;
    if (avail == 0U) {
        cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
        avail = cached_write_idx_ - r;
        if (avail == 0U) {
            return 0U;
        }
    }

    const std::size_t to_pop =
        std::min<std::size_t>(max_count, static_cast<std::size_t>(avail));
    for (std::size_t i = 0U; i < to_pop; ++i) {
        out_events[i] = slots_[static_cast<std::size_t>(r + i) & mask_];
    }
    read_idx_.store(r + static_cast<std::uint64_t>(to_pop), std::memory_order_release);
    return to_pop;
}

MpscRingBuffer::MpscRingBuffer(std::size_t requested_capacity) noexcept {
    const std::size_t cap = normalize_ring_capacity(requested_capacity, sizeof(Slot));
    if (cap == 0U) {
        return;
    }

    void* raw = hal::aligned_alloc_bytes(kCacheLineBytes, cap * sizeof(Slot));
    if (raw == nullptr) {
        return;
    }

    slots_ = static_cast<Slot*>(raw);
    for (std::size_t i = 0U; i < cap; ++i) {
        std::construct_at(&slots_[i]);
        slots_[i].sequence.store(static_cast<std::uint64_t>(i), std::memory_order_relaxed);
    }
    capacity_ = cap;
    mask_ = cap - 1U;
}

MpscRingBuffer::~MpscRingBuffer() {
    if (slots_ != nullptr) {
        std::destroy_n(slots_, capacity_);
        hal::aligned_free_bytes(slots_);
        slots_ = nullptr;
    }
    capacity_ = 0U;
    mask_ = 0U;
}

bool MpscRingBuffer::is_valid() const noexcept {
    return slots_ != nullptr && capacity_ >= 2U;
}

std::size_t MpscRingBuffer::capacity() const noexcept {
    return capacity_;
}

std::size_t MpscRingBuffer::approximate_size() const noexcept {
    const std::uint64_t w = enqueue_pos_.load(std::memory_order_acquire);
    const std::uint64_t r = dequeue_pos_.load(std::memory_order_acquire);
    return (w >= r) ? static_cast<std::size_t>(w - r) : 0U;
}

bool MpscRingBuffer::empty() const noexcept {
    return approximate_size() == 0U;
}

std::uint64_t MpscRingBuffer::dropped_count() const noexcept {
    return dropped_.load(std::memory_order_relaxed);
}

bool MpscRingBuffer::try_push(const TelemetryEvent& event) noexcept {
    if (!is_valid()) {
        return false;
    }

    std::uint64_t pos = enqueue_pos_.load(std::memory_order_relaxed);
    while (true) {
        Slot& slot = slots_[static_cast<std::size_t>(pos) & mask_];
        const std::uint64_t seq = slot.sequence.load(std::memory_order_acquire);
        if (seq == pos) {
            if (enqueue_pos_.compare_exchange_weak(pos, pos + 1U, std::memory_order_relaxed,
                                                    std::memory_order_relaxed)) {
                slot.event = event;
                slot.sequence.store(pos + 1U, std::memory_order_release);
                return true;
            }
        } else if (seq < pos) {
            dropped_.fetch_add(1U, std::memory_order_relaxed);
            return false;
        } else {
            pos = enqueue_pos_.load(std::memory_order_relaxed);
        }
    }
}

std::size_t MpscRingBuffer::try_push_batch(const TelemetryEvent* events,
                                           std::size_t count) noexcept {
    if (!is_valid() || events == nullptr || count == 0U) {
        return 0U;
    }

    std::size_t pushed = 0U;
    for (std::size_t i = 0U; i < count; ++i) {
        if (!try_push(events[i])) {
            const std::size_t rem = count - i - 1U;
            if (rem > 0U) {
                dropped_.fetch_add(static_cast<std::uint64_t>(rem), std::memory_order_relaxed);
            }
            break;
        }
        ++pushed;
    }
    return pushed;
}

bool MpscRingBuffer::try_pop(TelemetryEvent& out_event) noexcept {
    if (!is_valid()) {
        return false;
    }

    const std::uint64_t pos = dequeue_pos_.load(std::memory_order_relaxed);
    Slot& slot = slots_[static_cast<std::size_t>(pos) & mask_];
    const std::uint64_t expected = pos + 1U;
    const std::uint64_t seq = slot.sequence.load(std::memory_order_acquire);
    if (seq != expected) {
        return false;
    }

    out_event = slot.event;
    dequeue_pos_.store(expected, std::memory_order_release);
    slot.sequence.store(pos + static_cast<std::uint64_t>(capacity_), std::memory_order_release);
    return true;
}

std::size_t MpscRingBuffer::try_pop_batch(TelemetryEvent* out_events,
                                          std::size_t max_count) noexcept {
    if (!is_valid() || out_events == nullptr || max_count == 0U) {
        return 0U;
    }

    std::size_t popped = 0U;
    while (popped < max_count) {
        if (!try_pop(out_events[popped])) {
            break;
        }
        ++popped;
    }
    return popped;
}

} // namespace kshar::telemetry
