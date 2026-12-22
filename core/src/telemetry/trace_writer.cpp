// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace kshar::telemetry {

namespace {

constexpr std::uint32_t kCrc32cPolyReflected = 0x82F63B78U;

consteval std::array<std::uint32_t, 256> make_crc32c_table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0U; i < 256U; ++i) {
        std::uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 1U) != 0U) {
                crc = (crc >> 1U) ^ kCrc32cPolyReflected;
            } else {
                crc >>= 1U;
            }
        }
        table[i] = crc;
    }
    return table;
}

constexpr std::array<std::uint32_t, 256> kCrc32cTable = make_crc32c_table();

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

void write_f64_le(std::uint8_t* dst, double val) noexcept {
    write_le64(dst, std::bit_cast<std::uint64_t>(val));
}

void encode_event(std::uint8_t* dst, const TelemetryEvent& ev) noexcept {
    write_le64(dst + 0U, ev.timestamp_ns);
    write_le64(dst + 8U, ev.run_id);
    write_le64(dst + 16U, ev.op_id);
    write_le64(dst + 24U, ev.payload_u64);
    write_f64_le(dst + 32U, ev.metric_value);
    write_le32(dst + 40U, ev.worker_id);
    write_le32(dst + 44U, ev.target_id);
    write_le32(dst + 48U, ev.flags);
    dst[52] = static_cast<std::uint8_t>(ev.kind);
    dst[53] = ev.status;
    write_le16(dst + 54U, ev.reserved);
    write_le64(dst + 56U, ev.seq);
}

} // namespace

std::uint32_t crc32c(const void* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0U) {
        return 0U;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = 0U; i < len; ++i) {
        const std::uint8_t idx = static_cast<std::uint8_t>((crc ^ bytes[i]) & 0xFFU);
        crc = (crc >> 8U) ^ kCrc32cTable[idx];
    }
    return crc ^ 0xFFFFFFFFU;
}

TraceWriter::TraceWriter(std::size_t flush_threshold_events) noexcept
    : flush_threshold_events_(std::max<std::size_t>(flush_threshold_events, 1U)) {}

TraceWriter::~TraceWriter() {
    if (is_open()) {
        static_cast<void>(close());
    }
}

StatusCode TraceWriter::open(std::string_view path, std::uint64_t campaign_seed,
                             std::uint64_t run_id, std::uint64_t created_unix_ns) {
    if (is_open() || path.empty()) {
        return StatusCode::InvalidArgument;
    }

    const std::string path_str(path);
    file_ = std::fopen(path_str.c_str(), "wb");
    if (file_ == nullptr) {
        return StatusCode::IoError;
    }

    const StatusCode hdr_rc = init_stream_header(campaign_seed, run_id, created_unix_ns);
    if (hdr_rc != StatusCode::Ok) {
        std::fclose(file_);
        file_ = nullptr;
        return hdr_rc;
    }
    return StatusCode::Ok;
}

StatusCode TraceWriter::open_memory(std::vector<std::uint8_t>* sink, std::uint64_t campaign_seed,
                                    std::uint64_t run_id, std::uint64_t created_unix_ns) {
    if (is_open() || sink == nullptr) {
        return StatusCode::InvalidArgument;
    }

    sink->clear();
    memory_sink_ = sink;

    const StatusCode hdr_rc = init_stream_header(campaign_seed, run_id, created_unix_ns);
    if (hdr_rc != StatusCode::Ok) {
        memory_sink_ = nullptr;
        return hdr_rc;
    }
    return StatusCode::Ok;
}

bool TraceWriter::is_open() const noexcept {
    return file_ != nullptr || memory_sink_ != nullptr;
}

StatusCode TraceWriter::init_stream_header(std::uint64_t campaign_seed, std::uint64_t run_id,
                                             std::uint64_t created_unix_ns) {
    events_written_ = 0U;
    chunks_written_ = 0U;
    bytes_written_ = 0U;
    batch_buf_.clear();
    batch_buf_.reserve(std::min<std::size_t>(flush_threshold_events_, 4096U));

    std::array<std::uint8_t, kTraceFileHeaderBytes> hdr{};
    std::copy(kTraceFileMagic.begin(), kTraceFileMagic.end(), hdr.begin());
    write_le16(hdr.data() + 8U, kTraceFormatMajor);
    write_le16(hdr.data() + 10U, kTraceFormatMinor);
    write_le32(hdr.data() + 12U, kTraceFlagLittleEndian);
    write_le64(hdr.data() + 16U, campaign_seed);
    write_le64(hdr.data() + 24U, run_id);
    write_le64(hdr.data() + 32U, created_unix_ns);
    write_le32(hdr.data() + 40U, static_cast<std::uint32_t>(kTraceFileHeaderBytes));
    write_le32(hdr.data() + 44U, static_cast<std::uint32_t>(sizeof(TelemetryEvent)));
    write_le64(hdr.data() + 48U, 0ULL);
    const std::uint32_t hdr_crc = crc32c(hdr.data(), 56U);
    write_le32(hdr.data() + 56U, hdr_crc);
    write_le32(hdr.data() + 60U, 0U);

    return write_raw(hdr.data(), hdr.size());
}

StatusCode TraceWriter::write_raw(const std::uint8_t* bytes, std::size_t count) {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    if (count == 0U) {
        return StatusCode::Ok;
    }
    if (bytes == nullptr) {
        return StatusCode::InvalidArgument;
    }

    if (file_ != nullptr) {
        const std::size_t written = std::fwrite(bytes, 1U, count, file_);
        if (written != count) {
            return StatusCode::IoError;
        }
    } else if (memory_sink_ != nullptr) {
        memory_sink_->insert(memory_sink_->end(), bytes, bytes + count);
    }

    bytes_written_ += static_cast<std::uint64_t>(count);
    return StatusCode::Ok;
}

StatusCode TraceWriter::emit_chunk(TraceChunkType chunk_type, std::uint32_t record_count,
                                   const std::uint8_t* payload, std::size_t payload_bytes) {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    if (payload_bytes > kMaxTraceChunkBytes) {
        return StatusCode::OutOfBounds;
    }
    if (payload_bytes > 0U && payload == nullptr) {
        return StatusCode::InvalidArgument;
    }

    const std::uint32_t payload_crc =
        (payload_bytes > 0U) ? crc32c(payload, payload_bytes) : 0U;

    std::array<std::uint8_t, kTraceChunkHeaderBytes> chdr{};
    std::copy(kTraceChunkMagic.begin(), kTraceChunkMagic.end(), chdr.begin());
    write_le16(chdr.data() + 4U, static_cast<std::uint16_t>(chunk_type));
    write_le16(chdr.data() + 6U, 0U);
    write_le32(chdr.data() + 8U, record_count);
    write_le32(chdr.data() + 12U, static_cast<std::uint32_t>(payload_bytes));
    write_le64(chdr.data() + 16U, chunks_written_);
    write_le32(chdr.data() + 24U, payload_crc);
    const std::uint32_t hdr_crc = crc32c(chdr.data(), 28U);
    write_le32(chdr.data() + 28U, hdr_crc);

    const StatusCode hrc = write_raw(chdr.data(), chdr.size());
    if (hrc != StatusCode::Ok) {
        return hrc;
    }
    if (payload_bytes > 0U) {
        const StatusCode prc = write_raw(payload, payload_bytes);
        if (prc != StatusCode::Ok) {
            return prc;
        }
    }

    ++chunks_written_;
    return StatusCode::Ok;
}

StatusCode TraceWriter::write_event(const TelemetryEvent& event) {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    batch_buf_.push_back(event);
    if (batch_buf_.size() >= flush_threshold_events_) {
        return flush();
    }
    return StatusCode::Ok;
}

StatusCode TraceWriter::emit_event_slices(const TelemetryEvent* events, std::size_t count) {
    constexpr std::size_t kMaxEventsPerChunk = kMaxTraceChunkBytes / sizeof(TelemetryEvent);
    std::size_t offset = 0U;
    while (offset < count) {
        const std::size_t slice_count = std::min<std::size_t>(count - offset, kMaxEventsPerChunk);
        const std::size_t slice_bytes = slice_count * sizeof(TelemetryEvent);
        wire_scratch_.resize(slice_bytes);
        for (std::size_t i = 0U; i < slice_count; ++i) {
            encode_event(wire_scratch_.data() + (i * sizeof(TelemetryEvent)), events[offset + i]);
        }

        const StatusCode rc =
            emit_chunk(TraceChunkType::Events, static_cast<std::uint32_t>(slice_count),
                       wire_scratch_.data(), slice_bytes);
        if (rc != StatusCode::Ok) {
            return rc;
        }
        events_written_ += static_cast<std::uint64_t>(slice_count);
        offset += slice_count;
    }
    return StatusCode::Ok;
}

StatusCode TraceWriter::write_events(const TelemetryEvent* events, std::size_t count) {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    if (count == 0U) {
        return StatusCode::Ok;
    }
    if (events == nullptr) {
        return StatusCode::InvalidArgument;
    }

    if (!batch_buf_.empty()) {
        const StatusCode frc = flush();
        if (frc != StatusCode::Ok) {
            return frc;
        }
    }
    return emit_event_slices(events, count);
}

StatusCode TraceWriter::write_hdr_summary(const HdrSummary& summary) {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    if (!batch_buf_.empty()) {
        const StatusCode frc = flush();
        if (frc != StatusCode::Ok) {
            return frc;
        }
    }

    std::array<std::uint8_t, kTraceHdrSummaryPayloadBytes> payload{};
    write_le64(payload.data() + 0U, summary.total_count);
    write_le64(payload.data() + 8U, summary.min_value);
    write_le64(payload.data() + 16U, summary.max_value);
    write_f64_le(payload.data() + 24U, summary.mean);
    write_f64_le(payload.data() + 32U, summary.stddev);
    write_f64_le(payload.data() + 40U, summary.p50);
    write_f64_le(payload.data() + 48U, summary.p95);
    write_f64_le(payload.data() + 56U, summary.p99);
    write_f64_le(payload.data() + 64U, summary.p99_9);
    write_f64_le(payload.data() + 72U, summary.p99_99);

    return emit_chunk(TraceChunkType::HdrSummary, 1U, payload.data(), payload.size());
}

StatusCode TraceWriter::write_metadata(std::string_view utf8_metadata) {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    if (utf8_metadata.size() > kMaxTraceMetadataBytes) {
        return StatusCode::OutOfBounds;
    }
    if (!batch_buf_.empty()) {
        const StatusCode frc = flush();
        if (frc != StatusCode::Ok) {
            return frc;
        }
    }

    wire_scratch_.assign(utf8_metadata.begin(), utf8_metadata.end());
    return emit_chunk(TraceChunkType::MetadataText, 1U,
                      wire_scratch_.empty() ? nullptr : wire_scratch_.data(),
                      wire_scratch_.size());
}

StatusCode TraceWriter::flush() {
    if (!is_open()) {
        return StatusCode::InvalidArgument;
    }
    if (!batch_buf_.empty()) {
        const StatusCode rc = emit_event_slices(batch_buf_.data(), batch_buf_.size());
        if (rc != StatusCode::Ok) {
            return rc;
        }
        batch_buf_.clear();
    }

    if (file_ != nullptr && std::fflush(file_) != 0) {
        return StatusCode::IoError;
    }
    return StatusCode::Ok;
}

StatusCode TraceWriter::close() {
    if (!is_open()) {
        return StatusCode::Ok;
    }

    StatusCode final_rc = flush();

    if (final_rc == StatusCode::Ok) {
        std::array<std::uint8_t, kTraceEosPayloadBytes> eos{};
        write_le64(eos.data() + 0U, events_written_);
        write_le64(eos.data() + 8U, chunks_written_ + 1U);
        final_rc = emit_chunk(TraceChunkType::EndOfStream, 0U, eos.data(), eos.size());
    }

    if (file_ != nullptr) {
        if (std::fflush(file_) != 0 && final_rc == StatusCode::Ok) {
            final_rc = StatusCode::IoError;
        }
        if (std::fclose(file_) != 0 && final_rc == StatusCode::Ok) {
            final_rc = StatusCode::IoError;
        }
        file_ = nullptr;
    }
    memory_sink_ = nullptr;
    batch_buf_.clear();
    return final_rc;
}

std::uint64_t TraceWriter::events_written() const noexcept {
    return events_written_;
}

std::uint64_t TraceWriter::chunks_written() const noexcept {
    return chunks_written_;
}

std::uint64_t TraceWriter::bytes_written() const noexcept {
    return bytes_written_;
}

} // namespace kshar::telemetry
