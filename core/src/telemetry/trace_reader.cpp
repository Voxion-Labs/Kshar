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

[[nodiscard]] double read_f64_le(const std::uint8_t* src) noexcept {
    return std::bit_cast<double>(read_le64(src));
}

[[nodiscard]] bool decode_event(const std::uint8_t* src, TelemetryEvent& out_ev) noexcept {
    const std::uint8_t raw_kind = src[52];
    if (raw_kind > static_cast<std::uint8_t>(EventKind::AnomalyDetected)) {
        return false;
    }

    out_ev.timestamp_ns = read_le64(src + 0U);
    out_ev.run_id = read_le64(src + 8U);
    out_ev.op_id = read_le64(src + 16U);
    out_ev.payload_u64 = read_le64(src + 24U);
    out_ev.metric_value = read_f64_le(src + 32U);
    out_ev.worker_id = read_le32(src + 40U);
    out_ev.target_id = read_le32(src + 44U);
    out_ev.flags = read_le32(src + 48U);
    out_ev.kind = static_cast<EventKind>(raw_kind);
    out_ev.status = src[53];
    out_ev.reserved = read_le16(src + 54U);
    out_ev.seq = read_le64(src + 56U);
    return true;
}

[[nodiscard]] HdrSummary decode_hdr_summary(const std::uint8_t* src) noexcept {
    HdrSummary summary{};
    summary.total_count = read_le64(src + 0U);
    summary.min_value = read_le64(src + 8U);
    summary.max_value = read_le64(src + 16U);
    summary.mean = read_f64_le(src + 24U);
    summary.stddev = read_f64_le(src + 32U);
    summary.p50 = read_f64_le(src + 40U);
    summary.p95 = read_f64_le(src + 48U);
    summary.p99 = read_f64_le(src + 56U);
    summary.p99_9 = read_f64_le(src + 64U);
    summary.p99_99 = read_f64_le(src + 72U);
    return summary;
}

[[nodiscard]] bool validate_chunk_envelope(const TraceChunkHeader& chdr) noexcept {
    if (chdr.chunk_flags != 0U || chdr.payload_bytes > kMaxTraceChunkBytes) {
        return false;
    }

    switch (chdr.chunk_type) {
    case TraceChunkType::Events: {
        constexpr std::uint64_t kMaxEventsPerChunk =
            kMaxTraceChunkBytes / sizeof(TelemetryEvent);
        if (chdr.record_count > kMaxEventsPerChunk) {
            return false;
        }
        return (static_cast<std::uint64_t>(chdr.record_count) * sizeof(TelemetryEvent)) ==
               static_cast<std::uint64_t>(chdr.payload_bytes);
    }
    case TraceChunkType::HdrSummary:
        return chdr.record_count == 1U &&
               chdr.payload_bytes == static_cast<std::uint32_t>(kTraceHdrSummaryPayloadBytes);
    case TraceChunkType::MetadataText:
        return chdr.record_count == 1U && chdr.payload_bytes <= kMaxTraceMetadataBytes;
    case TraceChunkType::EndOfStream:
        return chdr.record_count == 0U &&
               chdr.payload_bytes == static_cast<std::uint32_t>(kTraceEosPayloadBytes);
    }
    return false;
}

} // namespace

TraceReader::~TraceReader() {
    close();
}

StatusCode TraceReader::open(std::string_view path) {
    if (open_ || path.empty()) {
        return StatusCode::InvalidArgument;
    }

    const std::string path_str(path);
    file_ = std::fopen(path_str.c_str(), "rb");
    if (file_ == nullptr) {
        return StatusCode::IoError;
    }

    open_ = true;
    const StatusCode rc = parse_and_validate_header();
    if (rc != StatusCode::Ok) {
        close();
        return rc;
    }
    return StatusCode::Ok;
}

StatusCode TraceReader::open_memory(const std::uint8_t* data, std::size_t size) {
    if (open_) {
        return StatusCode::InvalidArgument;
    }
    if (size > 0U && data == nullptr) {
        return StatusCode::InvalidArgument;
    }

    memory_data_ = data;
    memory_size_ = size;
    memory_offset_ = 0U;
    open_ = true;

    const StatusCode rc = parse_and_validate_header();
    if (rc != StatusCode::Ok) {
        close();
        return rc;
    }
    return StatusCode::Ok;
}

void TraceReader::close() noexcept {
    if (file_ != nullptr) {
        static_cast<void>(std::fclose(file_));
        file_ = nullptr;
    }
    memory_data_ = nullptr;
    memory_size_ = 0U;
    memory_offset_ = 0U;
    open_ = false;
    saw_eos_ = false;
    file_header_ = TraceFileHeader{};
    expected_chunk_seq_ = 0U;
    events_read_ = 0U;
    chunks_read_ = 0U;
}

bool TraceReader::is_open() const noexcept {
    return open_;
}

const TraceFileHeader& TraceReader::file_header() const noexcept {
    return file_header_;
}

TraceReader::ReadStatus TraceReader::read_exact_bytes(std::uint8_t* dst,
                                                      std::size_t count) noexcept {
    if (!open_) {
        return ReadStatus::ShortOrError;
    }
    if (count == 0U) {
        return ReadStatus::Ok;
    }
    if (dst == nullptr) {
        return ReadStatus::ShortOrError;
    }

    if (file_ != nullptr) {
        const std::size_t got = std::fread(dst, 1U, count, file_);
        if (got == count) {
            return ReadStatus::Ok;
        }
        if (got == 0U && std::feof(file_) != 0 && std::ferror(file_) == 0) {
            return ReadStatus::ExactEof;
        }
        return ReadStatus::ShortOrError;
    }

    if (memory_offset_ >= memory_size_) {
        return ReadStatus::ExactEof;
    }
    const std::size_t avail = memory_size_ - memory_offset_;
    if (avail < count) {
        return ReadStatus::ShortOrError;
    }
    std::memcpy(dst, memory_data_ + memory_offset_, count);
    memory_offset_ += count;
    return ReadStatus::Ok;
}

bool TraceReader::at_stream_end() noexcept {
    if (!open_) {
        return true;
    }
    if (file_ != nullptr) {
        const int ch = std::fgetc(file_);
        if (ch == EOF) {
            return std::ferror(file_) == 0;
        }
        static_cast<void>(std::ungetc(ch, file_));
        return false;
    }
    return memory_offset_ >= memory_size_;
}

StatusCode TraceReader::parse_and_validate_header() {
    std::array<std::uint8_t, kTraceFileHeaderBytes> raw{};
    if (read_exact_bytes(raw.data(), raw.size()) != ReadStatus::Ok) {
        return StatusCode::CorruptTrace;
    }

    if (!std::equal(kTraceFileMagic.begin(), kTraceFileMagic.end(), raw.begin())) {
        return StatusCode::CorruptTrace;
    }

    const std::uint16_t major = read_le16(raw.data() + 8U);
    const std::uint16_t minor = read_le16(raw.data() + 10U);
    const std::uint32_t flags = read_le32(raw.data() + 12U);
    const std::uint64_t seed = read_le64(raw.data() + 16U);
    const std::uint64_t run_id = read_le64(raw.data() + 24U);
    const std::uint64_t created_ns = read_le64(raw.data() + 32U);
    const std::uint32_t hdr_size = read_le32(raw.data() + 40U);
    const std::uint32_t rec_size = read_le32(raw.data() + 44U);
    const std::uint64_t reserved = read_le64(raw.data() + 48U);
    const std::uint32_t hdr_crc = read_le32(raw.data() + 56U);
    const std::uint32_t tail_reserved = read_le32(raw.data() + 60U);

    if (major != kTraceFormatMajor || flags != kTraceFlagLittleEndian ||
        hdr_size != static_cast<std::uint32_t>(kTraceFileHeaderBytes) ||
        rec_size != static_cast<std::uint32_t>(sizeof(TelemetryEvent)) || reserved != 0ULL ||
        tail_reserved != 0U) {
        return StatusCode::CorruptTrace;
    }

    if (crc32c(raw.data(), 56U) != hdr_crc) {
        return StatusCode::CorruptTrace;
    }

    file_header_ = TraceFileHeader{
        .format_major = major,
        .format_minor = minor,
        .flags = flags,
        .campaign_seed = seed,
        .run_id = run_id,
        .created_unix_ns = created_ns,
        .header_size = hdr_size,
        .event_record_size = rec_size,
        .header_crc32c = hdr_crc,
    };
    expected_chunk_seq_ = 0U;
    events_read_ = 0U;
    chunks_read_ = 0U;
    saw_eos_ = false;
    return StatusCode::Ok;
}

StatusCode TraceReader::next_chunk(TraceChunk& out_chunk, bool& out_eof) {
    out_eof = false;
    out_chunk = TraceChunk{};
    if (!open_) {
        return StatusCode::InvalidArgument;
    }

    if (saw_eos_) {
        if (!at_stream_end()) {
            return StatusCode::CorruptTrace;
        }
        out_eof = true;
        return StatusCode::Ok;
    }

    std::array<std::uint8_t, kTraceChunkHeaderBytes> chdr_raw{};
    const ReadStatus hdr_rs = read_exact_bytes(chdr_raw.data(), chdr_raw.size());
    if (hdr_rs == ReadStatus::ExactEof) {
        out_eof = true;
        return StatusCode::Ok;
    }
    if (hdr_rs != ReadStatus::Ok) {
        return StatusCode::CorruptTrace;
    }

    if (!std::equal(kTraceChunkMagic.begin(), kTraceChunkMagic.end(), chdr_raw.begin())) {
        return StatusCode::CorruptTrace;
    }

    const std::uint32_t expected_hdr_crc = read_le32(chdr_raw.data() + 28U);
    if (crc32c(chdr_raw.data(), 28U) != expected_hdr_crc) {
        return StatusCode::CorruptTrace;
    }

    const std::uint16_t raw_type = read_le16(chdr_raw.data() + 4U);
    if (raw_type < static_cast<std::uint16_t>(TraceChunkType::Events) ||
        raw_type > static_cast<std::uint16_t>(TraceChunkType::EndOfStream)) {
        return StatusCode::CorruptTrace;
    }

    const TraceChunkHeader chdr{
        .chunk_type = static_cast<TraceChunkType>(raw_type),
        .chunk_flags = read_le16(chdr_raw.data() + 6U),
        .record_count = read_le32(chdr_raw.data() + 8U),
        .payload_bytes = read_le32(chdr_raw.data() + 12U),
        .chunk_seq = read_le64(chdr_raw.data() + 16U),
        .payload_crc32c = read_le32(chdr_raw.data() + 24U),
        .header_crc32c = expected_hdr_crc,
    };

    if (chdr.chunk_seq != expected_chunk_seq_ || !validate_chunk_envelope(chdr)) {
        return StatusCode::CorruptTrace;
    }

    if (file_ == nullptr && (memory_size_ - memory_offset_) < chdr.payload_bytes) {
        return StatusCode::CorruptTrace;
    }

    wire_scratch_.resize(static_cast<std::size_t>(chdr.payload_bytes));
    if (chdr.payload_bytes > 0U &&
        read_exact_bytes(wire_scratch_.data(), wire_scratch_.size()) != ReadStatus::Ok) {
        return StatusCode::CorruptTrace;
    }

    const std::uint32_t actual_payload_crc =
        (chdr.payload_bytes > 0U) ? crc32c(wire_scratch_.data(), wire_scratch_.size()) : 0U;
    if (actual_payload_crc != chdr.payload_crc32c) {
        return StatusCode::CorruptTrace;
    }

    out_chunk.header = chdr;
    switch (chdr.chunk_type) {
    case TraceChunkType::Events: {
        out_chunk.events.resize(static_cast<std::size_t>(chdr.record_count));
        for (std::size_t i = 0U; i < out_chunk.events.size(); ++i) {
            if (!decode_event(wire_scratch_.data() + (i * sizeof(TelemetryEvent)),
                              out_chunk.events[i])) {
                return StatusCode::CorruptTrace;
            }
        }
        events_read_ += static_cast<std::uint64_t>(chdr.record_count);
        break;
    }
    case TraceChunkType::HdrSummary:
        out_chunk.hdr_summary = decode_hdr_summary(wire_scratch_.data());
        break;
    case TraceChunkType::MetadataText:
        out_chunk.metadata_text.resize(wire_scratch_.size());
        if (!wire_scratch_.empty()) {
            std::memcpy(out_chunk.metadata_text.data(), wire_scratch_.data(), wire_scratch_.size());
        }
        break;
    case TraceChunkType::EndOfStream: {
        out_chunk.eos.total_events_written = read_le64(wire_scratch_.data() + 0U);
        out_chunk.eos.total_chunks_written = read_le64(wire_scratch_.data() + 8U);
        if (out_chunk.eos.total_events_written != events_read_ ||
            out_chunk.eos.total_chunks_written != (chunks_read_ + 1U)) {
            return StatusCode::CorruptTrace;
        }
        saw_eos_ = true;
        break;
    }
    }

    ++expected_chunk_seq_;
    ++chunks_read_;
    return StatusCode::Ok;
}

StatusCode TraceReader::read_all(TraceStreamData& out_stream) {
    out_stream = TraceStreamData{};
    if (!open_) {
        return StatusCode::InvalidArgument;
    }

    out_stream.file_header = file_header_;
    TraceChunk chunk{};
    bool eof = false;

    while (true) {
        const StatusCode rc = next_chunk(chunk, eof);
        if (rc != StatusCode::Ok) {
            return rc;
        }
        if (eof) {
            break;
        }

        switch (chunk.header.chunk_type) {
        case TraceChunkType::Events:
            out_stream.events.insert(out_stream.events.end(), chunk.events.begin(),
                                     chunk.events.end());
            break;
        case TraceChunkType::HdrSummary:
            out_stream.hdr_summaries.push_back(chunk.hdr_summary);
            break;
        case TraceChunkType::MetadataText:
            out_stream.metadata_entries.push_back(chunk.metadata_text);
            break;
        case TraceChunkType::EndOfStream:
            out_stream.saw_end_of_stream = true;
            out_stream.eos = chunk.eos;
            break;
        }
    }

    out_stream.chunks_read = chunks_read_;
    return StatusCode::Ok;
}

std::uint64_t TraceReader::events_read() const noexcept {
    return events_read_;
}

std::uint64_t TraceReader::chunks_read() const noexcept {
    return chunks_read_;
}

} // namespace kshar::telemetry
