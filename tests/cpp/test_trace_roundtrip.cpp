// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

using kshar::StatusCode;
using kshar::telemetry::EventKind;
using kshar::telemetry::HdrHistogram;
using kshar::telemetry::HdrHistogramConfig;
using kshar::telemetry::HdrSummary;
using kshar::telemetry::TelemetryEvent;
using kshar::telemetry::TraceChunk;
using kshar::telemetry::TraceChunkType;
using kshar::telemetry::TraceReader;
using kshar::telemetry::TraceStreamData;
using kshar::telemetry::TraceWriter;

TelemetryEvent make_sample_event(std::size_t idx) noexcept {
    TelemetryEvent ev{};
    ev.timestamp_ns = 1'000'000ULL + static_cast<std::uint64_t>(idx) * 17ULL;
    ev.run_id = 99ULL;
    ev.op_id = static_cast<std::uint64_t>(idx);
    ev.payload_u64 = 0xCAFE0000ULL ^ static_cast<std::uint64_t>(idx * 131U);
    if (idx == 0U) {
        ev.metric_value = std::numeric_limits<double>::quiet_NaN();
    } else if (idx == 1U) {
        ev.metric_value = std::numeric_limits<double>::infinity();
    } else {
        ev.metric_value = -0.25 * static_cast<double>(idx);
    }
    ev.worker_id = static_cast<std::uint32_t>(idx & 7U);
    ev.target_id = static_cast<std::uint32_t>(idx & 31U);
    ev.flags = 0x05U;
    ev.kind = static_cast<EventKind>(1U + (idx % 7U));
    ev.status = static_cast<std::uint8_t>(StatusCode::Ok);
    ev.reserved = 0x1234U;
    ev.seq = static_cast<std::uint64_t>(idx);
    return ev;
}

int test_memory_roundtrip() {
    std::vector<std::uint8_t> trace_bytes;
    constexpr std::uint64_t kSeed = 0x1122334455667788ULL;
    constexpr std::uint64_t kRunId = 42ULL;
    constexpr std::uint64_t kCreatedNs = 1700000000000ULL;

    HdrHistogram hist(HdrHistogramConfig{1U, 100'000ULL, 3U});
    for (std::uint64_t v = 10U; v <= 1000U; v += 10U) {
        KSHAR_CHECK(hist.record(v));
    }
    const HdrSummary expected_hdr = hist.summarize();
    const std::string meta = "profile=baseline_sdc;dtype=float32";

    std::vector<TelemetryEvent> expected_events;
    expected_events.reserve(160U);
    for (std::size_t i = 0U; i < 160U; ++i) {
        expected_events.push_back(make_sample_event(i));
    }

    {
        TraceWriter writer(32U);
        KSHAR_CHECK(writer.open_memory(&trace_bytes, kSeed, kRunId, kCreatedNs) == StatusCode::Ok);
        KSHAR_CHECK(writer.write_metadata(meta) == StatusCode::Ok);
        for (std::size_t i = 0U; i < 70U; ++i) {
            KSHAR_CHECK(writer.write_event(expected_events[i]) == StatusCode::Ok);
        }
        KSHAR_CHECK(writer.write_events(expected_events.data() + 70U, 90U) == StatusCode::Ok);
        KSHAR_CHECK(writer.write_hdr_summary(expected_hdr) == StatusCode::Ok);
        KSHAR_CHECK(writer.close() == StatusCode::Ok);
        KSHAR_CHECK(writer.events_written() == 160ULL);
    }

    TraceReader reader;
    KSHAR_CHECK(reader.open_memory(trace_bytes.data(), trace_bytes.size()) == StatusCode::Ok);
    TraceStreamData stream{};
    KSHAR_CHECK(reader.read_all(stream) == StatusCode::Ok);
    KSHAR_CHECK(stream.file_header.campaign_seed == kSeed);
    KSHAR_CHECK(stream.file_header.run_id == kRunId);
    KSHAR_CHECK(stream.file_header.created_unix_ns == kCreatedNs);
    KSHAR_CHECK(stream.saw_end_of_stream);
    KSHAR_CHECK(stream.eos.total_events_written == 160ULL);
    KSHAR_CHECK(stream.metadata_entries.size() == 1U);
    KSHAR_CHECK(stream.metadata_entries[0] == meta);
    KSHAR_CHECK(stream.hdr_summaries.size() == 1U);
    KSHAR_CHECK(std::bit_cast<std::uint64_t>(stream.hdr_summaries[0].p99) ==
                std::bit_cast<std::uint64_t>(expected_hdr.p99));
    KSHAR_CHECK(stream.events.size() == expected_events.size());

    for (std::size_t i = 0U; i < expected_events.size(); ++i) {
        const TelemetryEvent& a = expected_events[i];
        const TelemetryEvent& b = stream.events[i];
        KSHAR_CHECK(a.timestamp_ns == b.timestamp_ns);
        KSHAR_CHECK(a.run_id == b.run_id);
        KSHAR_CHECK(a.op_id == b.op_id);
        KSHAR_CHECK(a.payload_u64 == b.payload_u64);
        KSHAR_CHECK(std::bit_cast<std::uint64_t>(a.metric_value) ==
                    std::bit_cast<std::uint64_t>(b.metric_value));
        KSHAR_CHECK(a.worker_id == b.worker_id);
        KSHAR_CHECK(a.target_id == b.target_id);
        KSHAR_CHECK(a.flags == b.flags);
        KSHAR_CHECK(a.kind == b.kind);
        KSHAR_CHECK(a.status == b.status);
        KSHAR_CHECK(a.reserved == b.reserved);
        KSHAR_CHECK(a.seq == b.seq);
    }

    return 0;
}

int test_file_streaming_roundtrip() {
    const std::filesystem::path tmp_path =
        std::filesystem::temp_directory_path() / "kshar_test_trace_roundtrip_v1.ksharbin";
    std::filesystem::remove(tmp_path);

    {
        TraceWriter writer(16U);
        KSHAR_CHECK(writer.open(tmp_path.string(), 777ULL, 888ULL) == StatusCode::Ok);
        for (std::size_t i = 0U; i < 20U; ++i) {
            KSHAR_CHECK(writer.write_event(make_sample_event(i + 10U)) == StatusCode::Ok);
        }
        KSHAR_CHECK(writer.write_metadata("disk-check") == StatusCode::Ok);
        KSHAR_CHECK(writer.close() == StatusCode::Ok);
    }

    {
        TraceReader reader;
        KSHAR_CHECK(reader.open(tmp_path.string()) == StatusCode::Ok);
        KSHAR_CHECK(reader.file_header().campaign_seed == 777ULL);

        std::size_t event_total = 0U;
        bool saw_meta = false;
        bool saw_eos = false;
        TraceChunk chunk{};
        bool eof = false;
        while (true) {
            KSHAR_CHECK(reader.next_chunk(chunk, eof) == StatusCode::Ok);
            if (eof) {
                break;
            }
            if (chunk.header.chunk_type == TraceChunkType::Events) {
                event_total += chunk.events.size();
            } else if (chunk.header.chunk_type == TraceChunkType::MetadataText) {
                saw_meta = (chunk.metadata_text == "disk-check");
            } else if (chunk.header.chunk_type == TraceChunkType::EndOfStream) {
                saw_eos = true;
            }
        }
        KSHAR_CHECK(event_total == 20U);
        KSHAR_CHECK(saw_meta);
        KSHAR_CHECK(saw_eos);
    }

    std::filesystem::remove(tmp_path);
    return 0;
}

int test_corruption_and_truncation_guards() {
    std::vector<std::uint8_t> trace_bytes;
    {
        TraceWriter writer(8U);
        KSHAR_CHECK(writer.open_memory(&trace_bytes, 1ULL, 2ULL) == StatusCode::Ok);
        for (std::size_t i = 0U; i < 12U; ++i) {
            KSHAR_CHECK(writer.write_event(make_sample_event(i)) == StatusCode::Ok);
        }
        KSHAR_CHECK(writer.close() == StatusCode::Ok);
    }

    // 1. Corrupt header magic / CRC.
    {
        std::vector<std::uint8_t> bad = trace_bytes;
        bad[0] = 'X';
        TraceReader reader;
        KSHAR_CHECK(reader.open_memory(bad.data(), bad.size()) == StatusCode::CorruptTrace);
    }

    // 2. Corrupt file header CRC via seed mutation.
    {
        std::vector<std::uint8_t> bad = trace_bytes;
        bad[16] ^= 0x01U;
        TraceReader reader;
        KSHAR_CHECK(reader.open_memory(bad.data(), bad.size()) == StatusCode::CorruptTrace);
    }

    // 3. Corrupt chunk payload triggers payload CRC-32C rejection.
    {
        std::vector<std::uint8_t> bad = trace_bytes;
        bad[kshar::telemetry::kTraceFileHeaderBytes + kshar::telemetry::kTraceChunkHeaderBytes +
            4U] ^= 0x80U;
        TraceReader reader;
        TraceStreamData stream{};
        KSHAR_CHECK(reader.open_memory(bad.data(), bad.size()) == StatusCode::Ok);
        KSHAR_CHECK(reader.read_all(stream) == StatusCode::CorruptTrace);
    }

    // 4. Truncating EndOfStream preserves earlier valid chunks without EOS flag.
    {
        std::vector<std::uint8_t> no_eos = trace_bytes;
        no_eos.resize(trace_bytes.size() -
                      (kshar::telemetry::kTraceChunkHeaderBytes +
                       kshar::telemetry::kTraceEosPayloadBytes));
        TraceReader reader;
        TraceStreamData stream{};
        KSHAR_CHECK(reader.open_memory(no_eos.data(), no_eos.size()) == StatusCode::Ok);
        KSHAR_CHECK(reader.read_all(stream) == StatusCode::Ok);
        KSHAR_CHECK(stream.events.size() == 12U);
        KSHAR_CHECK(!stream.saw_end_of_stream);
    }

    // 5. Partial trailing chunk triggers CorruptTrace.
    {
        std::vector<std::uint8_t> partial = trace_bytes;
        partial.pop_back();
        TraceReader reader;
        TraceStreamData stream{};
        KSHAR_CHECK(reader.open_memory(partial.data(), partial.size()) == StatusCode::Ok);
        KSHAR_CHECK(reader.read_all(stream) == StatusCode::CorruptTrace);
    }

    // 6. Trailing bytes past EndOfStream trigger CorruptTrace.
    {
        std::vector<std::uint8_t> trailing = trace_bytes;
        trailing.push_back(0x00U);
        TraceReader reader;
        TraceStreamData stream{};
        KSHAR_CHECK(reader.open_memory(trailing.data(), trailing.size()) == StatusCode::Ok);
        KSHAR_CHECK(reader.read_all(stream) == StatusCode::CorruptTrace);
    }

    // 7. Truncated file shorter than file header triggers CorruptTrace.
    {
        std::array<std::uint8_t, 12> tiny{};
        TraceReader reader;
        KSHAR_CHECK(reader.open_memory(tiny.data(), tiny.size()) == StatusCode::CorruptTrace);
    }

    return 0;
}

StatusCode collect_ipc_frames(const std::uint8_t* frame_bytes, std::size_t frame_len,
                              void* user_ctx) {
    auto* sink = static_cast<std::vector<std::uint8_t>*>(user_ctx);
    sink->insert(sink->end(), frame_bytes, frame_bytes + frame_len);
    return StatusCode::Ok;
}

int test_ipc_stream_framing() {
    using kshar::telemetry::IpcDecodedFrame;
    using kshar::telemetry::IpcFrameDecoder;
    using kshar::telemetry::IpcFrameEncoder;
    using kshar::telemetry::IpcFrameKind;
    using kshar::telemetry::SpscRingBuffer;

    SpscRingBuffer rb(16U);
    for (std::size_t i = 0U; i < 6U; ++i) {
        KSHAR_CHECK(rb.try_push(make_sample_event(i)));
    }

    std::vector<std::uint8_t> wire_stream;
    std::uint64_t next_seq = 0U;
    std::size_t drained = 0U;
    KSHAR_CHECK(kshar::telemetry::drain_spsc_to_ipc(rb, 16U, next_seq, &collect_ipc_frames,
                                                    &wire_stream, drained) == StatusCode::Ok);
    KSHAR_CHECK(drained == 6U);
    KSHAR_CHECK(next_seq == 1U);

    std::vector<std::uint8_t> hb_frame;
    KSHAR_CHECK(IpcFrameEncoder::encode_heartbeat(999'999ULL, next_seq++, hb_frame) ==
                StatusCode::Ok);
    wire_stream.insert(wire_stream.end(), hb_frame.begin(), hb_frame.end());

    // Feed in awkward 7-byte slices to verify incremental frame assembly.
    IpcFrameDecoder decoder;
    std::vector<IpcDecodedFrame> decoded;
    for (std::size_t off = 0U; off < wire_stream.size(); off += 7U) {
        const std::size_t n = std::min<std::size_t>(7U, wire_stream.size() - off);
        KSHAR_CHECK(decoder.feed(wire_stream.data() + off, n) == StatusCode::Ok);
        bool need_more = false;
        while (true) {
            IpcDecodedFrame frame{};
            KSHAR_CHECK(decoder.next_frame(frame, need_more) == StatusCode::Ok);
            if (need_more) {
                break;
            }
            decoded.push_back(frame);
        }
    }

    KSHAR_CHECK(decoded.size() == 2U);
    KSHAR_CHECK(decoded[0].kind == IpcFrameKind::EventsBatch);
    KSHAR_CHECK(decoded[0].events.size() == 6U);
    KSHAR_CHECK(decoded[0].events[3].payload_u64 == make_sample_event(3U).payload_u64);
    KSHAR_CHECK(decoded[1].kind == IpcFrameKind::Heartbeat);
    KSHAR_CHECK(decoded[1].heartbeat_timestamp_ns == 999'999ULL);

    const std::string ndjson = IpcFrameEncoder::format_event_ndjson(make_sample_event(0U));
    KSHAR_CHECK(ndjson.find("\"metric_value\":null") != std::string::npos);
    return 0;
}

} // namespace

int main() {
    if (test_memory_roundtrip() != 0) {
        return 1;
    }
    if (test_file_streaming_roundtrip() != 0) {
        return 1;
    }
    if (test_corruption_and_truncation_guards() != 0) {
        return 1;
    }
    if (test_ipc_stream_framing() != 0) {
        return 1;
    }
    return 0;
}
