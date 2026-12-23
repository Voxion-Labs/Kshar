// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace kshar::telemetry {

namespace {

constexpr std::size_t kHdrSummaryPayloadBytes = 80U;
constexpr std::size_t kHeartbeatPayloadBytes = 8U;
constexpr std::size_t kControlAckPayloadBytes = 4U;
constexpr std::size_t kDrainBatchSize = 256U;

void write_le16(std::uint8_t* dst, std::uint16_t val) noexcept {
    dst[0] = static_cast<std::uint8_t>(val & 0xFFU);
    dst[1] = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
}

void write_le32(std::uint8_t* dst, std::uint32_t val) noexcept {
    dst[0] = static_cast<std::uint8_t>(val & 0xFFU);
    dst[1] = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
    dst[2] = static_cast<std::uint8_t>((val >> 16U) & 0xFFU);
    dst[3] = static_cast<std::uint8_t>((val >> 24U) & 0xFFU);
}

void write_le64(std::uint8_t* dst, std::uint64_t val) noexcept {
    for (std::size_t i = 0U; i < 8U; ++i) {
        dst[i] = static_cast<std::uint8_t>((val >> (i * 8U)) & 0xFFULL);
    }
}

[[nodiscard]] std::uint16_t read_le16(const std::uint8_t* src) noexcept {
    return static_cast<std::uint16_t>(src[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(src[1]) << 8U);
}

[[nodiscard]] std::uint32_t read_le32(const std::uint8_t* src) noexcept {
    return static_cast<std::uint32_t>(src[0]) |
           (static_cast<std::uint32_t>(src[1]) << 8U) |
           (static_cast<std::uint32_t>(src[2]) << 16U) |
           (static_cast<std::uint32_t>(src[3]) << 24U);
}

[[nodiscard]] std::uint64_t read_le64(const std::uint8_t* src) noexcept {
    std::uint64_t out = 0U;
    for (std::size_t i = 0U; i < 8U; ++i) {
        out |= static_cast<std::uint64_t>(src[i]) << (i * 8U);
    }
    return out;
}

void encode_event_wire(std::uint8_t* dst, const TelemetryEvent& ev) noexcept {
    write_le64(dst + 0U, ev.timestamp_ns);
    write_le64(dst + 8U, ev.run_id);
    write_le64(dst + 16U, ev.op_id);
    write_le64(dst + 24U, ev.payload_u64);
    write_le64(dst + 32U, std::bit_cast<std::uint64_t>(ev.metric_value));
    write_le32(dst + 40U, ev.worker_id);
    write_le32(dst + 44U, ev.target_id);
    write_le32(dst + 48U, ev.flags);
    dst[52] = static_cast<std::uint8_t>(ev.kind);
    dst[53] = ev.status;
    write_le16(dst + 54U, ev.reserved);
    write_le64(dst + 56U, ev.seq);
}

[[nodiscard]] bool decode_event_wire(const std::uint8_t* src, TelemetryEvent& out_ev) noexcept {
    const std::uint8_t raw_kind = src[52];
    if (raw_kind > static_cast<std::uint8_t>(EventKind::AnomalyDetected)) {
        return false;
    }
    out_ev.timestamp_ns = read_le64(src + 0U);
    out_ev.run_id = read_le64(src + 8U);
    out_ev.op_id = read_le64(src + 16U);
    out_ev.payload_u64 = read_le64(src + 24U);
    out_ev.metric_value = std::bit_cast<double>(read_le64(src + 32U));
    out_ev.worker_id = read_le32(src + 40U);
    out_ev.target_id = read_le32(src + 44U);
    out_ev.flags = read_le32(src + 48U);
    out_ev.kind = static_cast<EventKind>(raw_kind);
    out_ev.status = src[53];
    out_ev.reserved = read_le16(src + 54U);
    out_ev.seq = read_le64(src + 56U);
    return true;
}

void finalize_ipc_header(IpcFrameKind kind, std::uint32_t payload_bytes, std::uint64_t sequence,
                         std::uint32_t payload_crc, std::uint8_t* dst) noexcept {
    std::copy(kIpcFrameMagic.begin(), kIpcFrameMagic.end(), dst);
    write_le16(dst + 4U, kIpcProtocolVersion);
    write_le16(dst + 6U, static_cast<std::uint16_t>(kind));
    write_le32(dst + 8U, payload_bytes);
    write_le64(dst + 12U, sequence);
    write_le32(dst + 20U, payload_crc);
    const std::uint32_t hdr_crc = crc32c(dst, 24U);
    write_le32(dst + 24U, hdr_crc);
}

[[nodiscard]] bool validate_ipc_envelope(IpcFrameKind kind, std::uint32_t payload_bytes) noexcept {
    if (payload_bytes > kMaxIpcFramePayloadBytes) {
        return false;
    }
    switch (kind) {
    case IpcFrameKind::EventsBatch:
        return (payload_bytes % sizeof(TelemetryEvent)) == 0U;
    case IpcFrameKind::HdrSummary:
        return payload_bytes == kHdrSummaryPayloadBytes;
    case IpcFrameKind::Heartbeat:
        return payload_bytes == kHeartbeatPayloadBytes;
    case IpcFrameKind::ControlAck:
        return payload_bytes == kControlAckPayloadBytes;
    }
    return false;
}

template <typename RingT>
StatusCode drain_ring_impl(RingT& ring, std::size_t max_events, std::uint64_t& next_sequence,
                           IpcEmitFn emit_fn, void* user_ctx, std::size_t& out_drained) {
    out_drained = 0U;
    if (emit_fn == nullptr || !ring.is_valid()) {
        return StatusCode::InvalidArgument;
    }
    if (max_events == 0U) {
        return StatusCode::Ok;
    }

    std::array<TelemetryEvent, kDrainBatchSize> batch{};
    std::vector<std::uint8_t> frame;

    while (out_drained < max_events) {
        const std::size_t want =
            std::min<std::size_t>(kDrainBatchSize, max_events - out_drained);
        const std::size_t got = ring.try_pop_batch(batch.data(), want);
        if (got == 0U) {
            break;
        }

        const StatusCode enc_rc =
            IpcFrameEncoder::encode_events(batch.data(), got, next_sequence, frame);
        if (enc_rc != StatusCode::Ok) {
            return enc_rc;
        }
        const StatusCode emit_rc = emit_fn(frame.data(), frame.size(), user_ctx);
        if (emit_rc != StatusCode::Ok) {
            return emit_rc;
        }
        ++next_sequence;
        out_drained += got;
    }

    return StatusCode::Ok;
}

} // namespace

StatusCode IpcFrameEncoder::encode_events(const TelemetryEvent* events, std::size_t count,
                                          std::uint64_t sequence,
                                          std::vector<std::uint8_t>& out_frame) {
    out_frame.clear();
    if (count > 0U && events == nullptr) {
        return StatusCode::InvalidArgument;
    }
    if (count > static_cast<std::size_t>(kMaxIpcFramePayloadBytes) / sizeof(TelemetryEvent)) {
        return StatusCode::OutOfBounds;
    }

    const std::size_t payload_bytes = count * sizeof(TelemetryEvent);
    out_frame.resize(kIpcFrameHeaderBytes + payload_bytes);
    for (std::size_t i = 0U; i < count; ++i) {
        encode_event_wire(out_frame.data() + kIpcFrameHeaderBytes + (i * sizeof(TelemetryEvent)),
                          events[i]);
    }

    const std::uint32_t payload_crc =
        (payload_bytes > 0U) ? crc32c(out_frame.data() + kIpcFrameHeaderBytes, payload_bytes)
                             : 0U;
    finalize_ipc_header(IpcFrameKind::EventsBatch, static_cast<std::uint32_t>(payload_bytes),
                        sequence, payload_crc, out_frame.data());
    return StatusCode::Ok;
}

StatusCode IpcFrameEncoder::encode_hdr_summary(const HdrSummary& summary, std::uint64_t sequence,
                                               std::vector<std::uint8_t>& out_frame) {
    out_frame.resize(kIpcFrameHeaderBytes + kHdrSummaryPayloadBytes);
    std::uint8_t* p = out_frame.data() + kIpcFrameHeaderBytes;
    write_le64(p + 0U, summary.total_count);
    write_le64(p + 8U, summary.min_value);
    write_le64(p + 16U, summary.max_value);
    write_le64(p + 24U, std::bit_cast<std::uint64_t>(summary.mean));
    write_le64(p + 32U, std::bit_cast<std::uint64_t>(summary.stddev));
    write_le64(p + 40U, std::bit_cast<std::uint64_t>(summary.p50));
    write_le64(p + 48U, std::bit_cast<std::uint64_t>(summary.p95));
    write_le64(p + 56U, std::bit_cast<std::uint64_t>(summary.p99));
    write_le64(p + 64U, std::bit_cast<std::uint64_t>(summary.p99_9));
    write_le64(p + 72U, std::bit_cast<std::uint64_t>(summary.p99_99));

    const std::uint32_t payload_crc = crc32c(p, kHdrSummaryPayloadBytes);
    finalize_ipc_header(IpcFrameKind::HdrSummary,
                        static_cast<std::uint32_t>(kHdrSummaryPayloadBytes), sequence, payload_crc,
                        out_frame.data());
    return StatusCode::Ok;
}

StatusCode IpcFrameEncoder::encode_heartbeat(std::uint64_t timestamp_ns, std::uint64_t sequence,
                                             std::vector<std::uint8_t>& out_frame) {
    out_frame.resize(kIpcFrameHeaderBytes + kHeartbeatPayloadBytes);
    std::uint8_t* p = out_frame.data() + kIpcFrameHeaderBytes;
    write_le64(p, timestamp_ns);
    const std::uint32_t payload_crc = crc32c(p, kHeartbeatPayloadBytes);
    finalize_ipc_header(IpcFrameKind::Heartbeat, static_cast<std::uint32_t>(kHeartbeatPayloadBytes),
                        sequence, payload_crc, out_frame.data());
    return StatusCode::Ok;
}

StatusCode IpcFrameEncoder::encode_control_ack(std::uint32_t ack_code, std::uint64_t sequence,
                                               std::vector<std::uint8_t>& out_frame) {
    out_frame.resize(kIpcFrameHeaderBytes + kControlAckPayloadBytes);
    std::uint8_t* p = out_frame.data() + kIpcFrameHeaderBytes;
    write_le32(p, ack_code);
    const std::uint32_t payload_crc = crc32c(p, kControlAckPayloadBytes);
    finalize_ipc_header(IpcFrameKind::ControlAck,
                        static_cast<std::uint32_t>(kControlAckPayloadBytes), sequence, payload_crc,
                        out_frame.data());
    return StatusCode::Ok;
}

std::string IpcFrameEncoder::format_event_ndjson(const TelemetryEvent& event) {
    char metric_buf[48]{};
    if (std::isfinite(event.metric_value)) {
        std::snprintf(metric_buf, sizeof(metric_buf), "%.17g", event.metric_value);
    } else {
        std::snprintf(metric_buf, sizeof(metric_buf), "null");
    }

    char line_buf[320]{};
    const int n = std::snprintf(
        line_buf, sizeof(line_buf),
        "{\"timestamp_ns\":%llu,\"run_id\":%llu,\"op_id\":%llu,\"payload_u64\":%llu,"
        "\"metric_value\":%s,\"worker_id\":%u,\"target_id\":%u,\"flags\":%u,"
        "\"kind\":%u,\"status\":%u,\"seq\":%llu}",
        static_cast<unsigned long long>(event.timestamp_ns),
        static_cast<unsigned long long>(event.run_id),
        static_cast<unsigned long long>(event.op_id),
        static_cast<unsigned long long>(event.payload_u64), metric_buf, event.worker_id,
        event.target_id, event.flags, static_cast<unsigned int>(event.kind),
        static_cast<unsigned int>(event.status), static_cast<unsigned long long>(event.seq));
    if (n <= 0) {
        return "{}";
    }
    return std::string(line_buf, static_cast<std::size_t>(std::min<int>(n, 319)));
}

IpcFrameDecoder::IpcFrameDecoder(std::size_t max_buffer_bytes) noexcept
    : max_buffer_bytes_(std::max<std::size_t>(max_buffer_bytes, kIpcFrameHeaderBytes)) {}

StatusCode IpcFrameDecoder::feed(const std::uint8_t* data, std::size_t len) {
    if (len == 0U) {
        return StatusCode::Ok;
    }
    if (data == nullptr) {
        return StatusCode::InvalidArgument;
    }

    compact_if_needed();
    const std::size_t avail = buffer_.size() - read_offset_;
    if (len > max_buffer_bytes_ || avail > (max_buffer_bytes_ - len)) {
        return StatusCode::MemoryLimitExceeded;
    }

    buffer_.insert(buffer_.end(), data, data + len);
    return StatusCode::Ok;
}

void IpcFrameDecoder::compact_if_needed() noexcept {
    if (read_offset_ == 0U) {
        return;
    }
    if (read_offset_ >= buffer_.size()) {
        buffer_.clear();
        read_offset_ = 0U;
        return;
    }
    if (read_offset_ >= 4096U && (read_offset_ * 2U) >= buffer_.size()) {
        const std::size_t rem = buffer_.size() - read_offset_;
        std::copy(buffer_.begin() + static_cast<std::ptrdiff_t>(read_offset_), buffer_.end(),
                  buffer_.begin());
        buffer_.resize(rem);
        read_offset_ = 0U;
    }
}

StatusCode IpcFrameDecoder::next_frame(IpcDecodedFrame& out_frame, bool& out_need_more) {
    out_frame = IpcDecodedFrame{};
    out_need_more = false;

    const std::size_t avail = buffer_.size() - read_offset_;
    if (avail < kIpcFrameHeaderBytes) {
        out_need_more = true;
        return StatusCode::Ok;
    }

    const std::uint8_t* hdr = buffer_.data() + read_offset_;
    if (!std::equal(kIpcFrameMagic.begin(), kIpcFrameMagic.end(), hdr)) {
        return StatusCode::CorruptTrace;
    }

    const std::uint32_t expected_hdr_crc = read_le32(hdr + 24U);
    if (crc32c(hdr, 24U) != expected_hdr_crc) {
        return StatusCode::CorruptTrace;
    }

    const std::uint16_t version = read_le16(hdr + 4U);
    const std::uint16_t raw_kind = read_le16(hdr + 6U);
    const std::uint32_t payload_bytes = read_le32(hdr + 8U);
    const std::uint64_t sequence = read_le64(hdr + 12U);
    const std::uint32_t payload_crc = read_le32(hdr + 20U);

    if (version != kIpcProtocolVersion ||
        raw_kind < static_cast<std::uint16_t>(IpcFrameKind::EventsBatch) ||
        raw_kind > static_cast<std::uint16_t>(IpcFrameKind::ControlAck)) {
        return StatusCode::CorruptTrace;
    }

    const auto kind = static_cast<IpcFrameKind>(raw_kind);
    if (!validate_ipc_envelope(kind, payload_bytes)) {
        return StatusCode::CorruptTrace;
    }

    const std::size_t total_frame_bytes =
        kIpcFrameHeaderBytes + static_cast<std::size_t>(payload_bytes);
    if (avail < total_frame_bytes) {
        out_need_more = true;
        return StatusCode::Ok;
    }

    const std::uint8_t* payload = hdr + kIpcFrameHeaderBytes;
    const std::uint32_t actual_payload_crc =
        (payload_bytes > 0U) ? crc32c(payload, payload_bytes) : 0U;
    if (actual_payload_crc != payload_crc) {
        return StatusCode::CorruptTrace;
    }

    out_frame.kind = kind;
    out_frame.sequence = sequence;

    switch (kind) {
    case IpcFrameKind::EventsBatch: {
        const std::size_t count = static_cast<std::size_t>(payload_bytes) / sizeof(TelemetryEvent);
        out_frame.events.resize(count);
        for (std::size_t i = 0U; i < count; ++i) {
            if (!decode_event_wire(payload + (i * sizeof(TelemetryEvent)), out_frame.events[i])) {
                return StatusCode::CorruptTrace;
            }
        }
        break;
    }
    case IpcFrameKind::HdrSummary:
        out_frame.hdr_summary.total_count = read_le64(payload + 0U);
        out_frame.hdr_summary.min_value = read_le64(payload + 8U);
        out_frame.hdr_summary.max_value = read_le64(payload + 16U);
        out_frame.hdr_summary.mean = std::bit_cast<double>(read_le64(payload + 24U));
        out_frame.hdr_summary.stddev = std::bit_cast<double>(read_le64(payload + 32U));
        out_frame.hdr_summary.p50 = std::bit_cast<double>(read_le64(payload + 40U));
        out_frame.hdr_summary.p95 = std::bit_cast<double>(read_le64(payload + 48U));
        out_frame.hdr_summary.p99 = std::bit_cast<double>(read_le64(payload + 56U));
        out_frame.hdr_summary.p99_9 = std::bit_cast<double>(read_le64(payload + 64U));
        out_frame.hdr_summary.p99_99 = std::bit_cast<double>(read_le64(payload + 72U));
        break;
    case IpcFrameKind::Heartbeat:
        out_frame.heartbeat_timestamp_ns = read_le64(payload);
        break;
    case IpcFrameKind::ControlAck:
        out_frame.ack_code = read_le32(payload);
        break;
    }

    read_offset_ += total_frame_bytes;
    compact_if_needed();
    return StatusCode::Ok;
}

void IpcFrameDecoder::reset() noexcept {
    buffer_.clear();
    read_offset_ = 0U;
}

std::size_t IpcFrameDecoder::buffered_bytes() const noexcept {
    return buffer_.size() - read_offset_;
}

StatusCode drain_spsc_to_ipc(SpscRingBuffer& ring, std::size_t max_events,
                             std::uint64_t& next_sequence, IpcEmitFn emit_fn, void* user_ctx,
                             std::size_t& out_drained) {
    return drain_ring_impl(ring, max_events, next_sequence, emit_fn, user_ctx, out_drained);
}

StatusCode drain_mpsc_to_ipc(MpscRingBuffer& ring, std::size_t max_events,
                             std::uint64_t& next_sequence, IpcEmitFn emit_fn, void* user_ctx,
                             std::size_t& out_drained) {
    return drain_ring_impl(ring, max_events, next_sequence, emit_fn, user_ctx, out_drained);
}

} // namespace kshar::telemetry
