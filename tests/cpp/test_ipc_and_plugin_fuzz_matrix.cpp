// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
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
using kshar::plugins::PluginDescriptor;
using kshar::plugins::PluginKind;
using kshar::plugins::PluginRegistry;
using kshar::telemetry::EventKind;
using kshar::telemetry::HdrSummary;
using kshar::telemetry::IpcDecodedFrame;
using kshar::telemetry::IpcFrameDecoder;
using kshar::telemetry::IpcFrameEncoder;
using kshar::telemetry::IpcFrameKind;
using kshar::telemetry::TelemetryEvent;
using kshar::telemetry::TraceReader;
using kshar::telemetry::TraceStreamData;

int test_ipc_split_steps_and_corruption_guards() {
    std::array<TelemetryEvent, 3> events{};
    for (std::size_t i = 0U; i < events.size(); ++i) {
        events[i].kind = EventKind::FaultInjected;
        events[i].seq = static_cast<std::uint64_t>(i + 1U);
        events[i].metric_value = static_cast<double>(i) * 1.5;
    }

    std::vector<std::uint8_t> stream_bytes;
    std::vector<std::uint8_t> f1;
    std::vector<std::uint8_t> f2;
    std::vector<std::uint8_t> f3;
    KSHAR_CHECK(IpcFrameEncoder::encode_events(events.data(), events.size(), 10ULL, f1) ==
                StatusCode::Ok);
    HdrSummary hdr{};
    hdr.total_count = 3U;
    hdr.p99 = 55.0;
    KSHAR_CHECK(IpcFrameEncoder::encode_hdr_summary(hdr, 11ULL, f2) == StatusCode::Ok);
    KSHAR_CHECK(IpcFrameEncoder::encode_heartbeat(999ULL, 12ULL, f3) == StatusCode::Ok);

    stream_bytes.insert(stream_bytes.end(), f1.begin(), f1.end());
    stream_bytes.insert(stream_bytes.end(), f2.begin(), f2.end());
    stream_bytes.insert(stream_bytes.end(), f3.begin(), f3.end());

    // Decode across varying chunk boundary sizes.
    const std::array<std::size_t, 5> steps{{1U, 3U, 7U, 17U, 64U}};
    for (const std::size_t step : steps) {
        IpcFrameDecoder decoder(static_cast<std::size_t>(256U) * 1024U);
        std::vector<IpcDecodedFrame> decoded;
        for (std::size_t off = 0U; off < stream_bytes.size(); off += step) {
            const std::size_t len = std::min<std::size_t>(step, stream_bytes.size() - off);
            KSHAR_CHECK(decoder.feed(stream_bytes.data() + off, len) == StatusCode::Ok);
            bool need_more = false;
            IpcDecodedFrame frame{};
            while (true) {
                const StatusCode rc = decoder.next_frame(frame, need_more);
                KSHAR_CHECK(rc == StatusCode::Ok);
                if (need_more) {
                    break;
                }
                decoded.push_back(frame);
            }
        }
        KSHAR_CHECK(decoded.size() == 3U);
        KSHAR_CHECK(decoded[0].kind == IpcFrameKind::EventsBatch);
        KSHAR_CHECK(decoded[0].events.size() == 3U);
        KSHAR_CHECK(decoded[1].kind == IpcFrameKind::HdrSummary);
        KSHAR_CHECK(decoded[1].hdr_summary.total_count == 3U);
        KSHAR_CHECK(decoded[2].kind == IpcFrameKind::Heartbeat);
        KSHAR_CHECK(decoded[2].heartbeat_timestamp_ns == 999ULL);
    }

    // Flip CRC/payload byte -> decoder must reject with CorruptTrace.
    std::vector<std::uint8_t> corrupt = f1;
    corrupt.back() ^= 0xFFU;
    IpcFrameDecoder bad_dec(static_cast<std::size_t>(64U) * 1024U);
    KSHAR_CHECK(bad_dec.feed(corrupt.data(), corrupt.size()) == StatusCode::Ok);
    bool need_more = false;
    IpcDecodedFrame out_f{};
    KSHAR_CHECK(bad_dec.next_frame(out_f, need_more) == StatusCode::CorruptTrace);

    // Oversized buffer overflow protection.
    IpcFrameDecoder small_dec(16U);
    KSHAR_CHECK(small_dec.feed(f1.data(), f1.size()) == StatusCode::MemoryLimitExceeded);
    return 0;
}

int test_trace_reader_corrupt_header_matrix() {
    const std::array<std::uint8_t, 8> bad_magic{{'B', 'A', 'D', 'M', 'A', 'G', 'I', 'C'}};
    TraceReader reader;
    KSHAR_CHECK(reader.open_memory(bad_magic.data(), bad_magic.size()) ==
                StatusCode::CorruptTrace);

    std::array<std::uint8_t, 64> short_zero{};
    KSHAR_CHECK(reader.open_memory(short_zero.data(), 12U) == StatusCode::CorruptTrace);

    std::array<std::uint8_t, 64> zero_hdr{};
    KSHAR_CHECK(reader.open_memory(zero_hdr.data(), zero_hdr.size()) == StatusCode::CorruptTrace);

    TraceStreamData unused{};
    KSHAR_CHECK(reader.read_all(unused) == StatusCode::InvalidArgument);
    return 0;
}

StatusCode dummy_fault(void* /*state*/, const kshar::plugins::PluginFaultRequest* /*req*/,
                       kshar::plugins::PluginExecutionStats* /*stats*/) {
    return StatusCode::Ok;
}

void write_le32(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v) noexcept {
    buf[off + 0U] = static_cast<std::uint8_t>(v & 0xFFU);
    buf[off + 1U] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
    buf[off + 2U] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
    buf[off + 3U] = static_cast<std::uint8_t>((v >> 24U) & 0xFFU);
}

int test_plugin_descriptor_wire_boundary_matrix() {
    std::string err;
    std::vector<std::uint8_t> short_blob(8U, 0U);
    KSHAR_CHECK(kshar::plugins::validate_plugin_descriptor_bytes(
                    short_blob.data(), short_blob.size(), &err) == StatusCode::PluginAbiMismatch);

    const std::string id = "voxion.matrix_plug";
    const std::string name = "Matrix Plug";
    const std::string ver = "1.0.0";
    const std::string author = "Voxion Labs";

    std::vector<std::uint8_t> wire(kshar::plugins::kPluginSerializedHeaderBytes + id.size() +
                                       name.size() + ver.size() + author.size(),
                                   0U);
    write_le32(wire, 0U, kshar::plugins::kPluginAbiMagic);
    write_le32(wire, 4U, static_cast<std::uint32_t>(sizeof(PluginDescriptor)));
    write_le32(wire, 8U, kshar::plugins::kPluginAbiMajor);
    write_le32(wire, 12U, kshar::plugins::kPluginAbiMinor);
    wire[16] = static_cast<std::uint8_t>(PluginKind::FaultModel);
    wire[24] = static_cast<std::uint8_t>(id.size());
    wire[25] = static_cast<std::uint8_t>(name.size());
    wire[26] = static_cast<std::uint8_t>(ver.size());
    wire[27] = static_cast<std::uint8_t>(author.size());
    wire[28] = 0x04U; // fault_fn only

    std::size_t cur = kshar::plugins::kPluginSerializedHeaderBytes;
    for (const std::string& field : {id, name, ver, author}) {
        std::memcpy(wire.data() + cur, field.data(), field.size());
        cur += field.size();
    }
    KSHAR_CHECK(kshar::plugins::validate_plugin_descriptor_bytes(wire.data(), wire.size(), &err) ==
                StatusCode::Ok);

    // Wrong ABI major -> PluginAbiMismatch.
    std::vector<std::uint8_t> bad_abi = wire;
    write_le32(bad_abi, 8U, 99U);
    KSHAR_CHECK(kshar::plugins::validate_plugin_descriptor_bytes(
                    bad_abi.data(), bad_abi.size(), &err) == StatusCode::PluginAbiMismatch);

    // Registry duplicate & missing lookup.
    PluginDescriptor desc{};
    desc.kind = PluginKind::FaultModel;
    desc.plugin_id = "voxion.matrix_plug";
    desc.name = "Matrix Plug";
    desc.version = "1.0.0";
    desc.author = "Voxion Labs";
    desc.fault_fn = &dummy_fault;

    PluginRegistry reg;
    KSHAR_CHECK(reg.register_plugin(&desc, "", nullptr, nullptr, &err) == StatusCode::Ok);
    KSHAR_CHECK(reg.unregister_plugin("voxion.matrix_plug") == StatusCode::Ok);
    KSHAR_CHECK(reg.unregister_plugin("voxion.matrix_plug") == StatusCode::OutOfBounds);
    return 0;
}

} // namespace

int main() {
    if (test_ipc_split_steps_and_corruption_guards() != 0) {
        return 1;
    }
    if (test_trace_reader_corrupt_header_matrix() != 0) {
        return 1;
    }
    if (test_plugin_descriptor_wire_boundary_matrix() != 0) {
        return 1;
    }
    return 0;
}
