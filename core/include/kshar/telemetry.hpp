// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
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

inline constexpr std::array<std::uint8_t, 8> kTraceFileMagic{'K', 'S', 'H', 'B',
                                                             'I', 'N', '0', '1'};
inline constexpr std::array<std::uint8_t, 4> kTraceChunkMagic{'K', 'C', 'H', 'K'};
inline constexpr std::uint16_t kTraceFormatMajor = 1U;
inline constexpr std::uint16_t kTraceFormatMinor = 0U;
inline constexpr std::uint32_t kTraceFlagLittleEndian = 1U;
inline constexpr std::size_t kTraceFileHeaderBytes = 64U;
inline constexpr std::size_t kTraceChunkHeaderBytes = 32U;
inline constexpr std::size_t kTraceHdrSummaryPayloadBytes = 80U;
inline constexpr std::size_t kTraceEosPayloadBytes = 16U;
inline constexpr std::uint32_t kMaxTraceChunkBytes = 16U * 1024U * 1024U;
inline constexpr std::uint32_t kMaxTraceMetadataBytes = 1024U * 1024U;

enum class TraceChunkType : std::uint16_t {
    Events = 1U,
    HdrSummary = 2U,
    MetadataText = 3U,
    EndOfStream = 4U,
};

struct TraceFileHeader {
    std::uint16_t format_major = kTraceFormatMajor;
    std::uint16_t format_minor = kTraceFormatMinor;
    std::uint32_t flags = kTraceFlagLittleEndian;
    std::uint64_t campaign_seed = 0U;
    std::uint64_t run_id = 0U;
    std::uint64_t created_unix_ns = 0U;
    std::uint32_t header_size = static_cast<std::uint32_t>(kTraceFileHeaderBytes);
    std::uint32_t event_record_size = static_cast<std::uint32_t>(sizeof(TelemetryEvent));
    std::uint32_t header_crc32c = 0U;
};

struct TraceChunkHeader {
    TraceChunkType chunk_type = TraceChunkType::Events;
    std::uint16_t chunk_flags = 0U;
    std::uint32_t record_count = 0U;
    std::uint32_t payload_bytes = 0U;
    std::uint64_t chunk_seq = 0U;
    std::uint32_t payload_crc32c = 0U;
    std::uint32_t header_crc32c = 0U;
};

// Compute reflected Castagnoli CRC-32C checksum over a raw byte span.
[[nodiscard]] KSHAR_API std::uint32_t crc32c(const void* data, std::size_t len) noexcept;

// Chunked, CRC-32C-verified binary trace writer for .ksharbin v1 streams and memory buffers.
class KSHAR_API TraceWriter {
public:
    explicit TraceWriter(std::size_t flush_threshold_events = 256U) noexcept;
    ~TraceWriter();

    TraceWriter(const TraceWriter&) = delete;
    TraceWriter& operator=(const TraceWriter&) = delete;
    TraceWriter(TraceWriter&&) = delete;
    TraceWriter& operator=(TraceWriter&&) = delete;

    [[nodiscard]] StatusCode open(std::string_view path, std::uint64_t campaign_seed,
                                  std::uint64_t run_id, std::uint64_t created_unix_ns = 0U);
    [[nodiscard]] StatusCode open_memory(std::vector<std::uint8_t>* sink,
                                         std::uint64_t campaign_seed, std::uint64_t run_id,
                                         std::uint64_t created_unix_ns = 0U);

    [[nodiscard]] bool is_open() const noexcept;
    [[nodiscard]] StatusCode write_event(const TelemetryEvent& event);
    [[nodiscard]] StatusCode write_events(const TelemetryEvent* events, std::size_t count);
    [[nodiscard]] StatusCode write_hdr_summary(const HdrSummary& summary);
    [[nodiscard]] StatusCode write_metadata(std::string_view utf8_metadata);
    [[nodiscard]] StatusCode flush();
    [[nodiscard]] StatusCode close();

    [[nodiscard]] std::uint64_t events_written() const noexcept;
    [[nodiscard]] std::uint64_t chunks_written() const noexcept;
    [[nodiscard]] std::uint64_t bytes_written() const noexcept;

private:
    [[nodiscard]] StatusCode init_stream_header(std::uint64_t campaign_seed, std::uint64_t run_id,
                                                std::uint64_t created_unix_ns);
    [[nodiscard]] StatusCode emit_event_slices(const TelemetryEvent* events, std::size_t count);
    [[nodiscard]] StatusCode emit_chunk(TraceChunkType chunk_type, std::uint32_t record_count,
                                        const std::uint8_t* payload, std::size_t payload_bytes);
    [[nodiscard]] StatusCode write_raw(const std::uint8_t* bytes, std::size_t count);

    std::size_t flush_threshold_events_ = 256U;
    std::FILE* file_ = nullptr;
    std::vector<std::uint8_t>* memory_sink_ = nullptr;
    std::vector<TelemetryEvent> batch_buf_;
    std::vector<std::uint8_t> wire_scratch_;
    std::uint64_t events_written_ = 0U;
    std::uint64_t chunks_written_ = 0U;
    std::uint64_t bytes_written_ = 0U;
};

struct TraceEndOfStream {
    std::uint64_t total_events_written = 0U;
    std::uint64_t total_chunks_written = 0U;
};

struct TraceChunk {
    TraceChunkHeader header{};
    std::vector<TelemetryEvent> events;
    HdrSummary hdr_summary{};
    std::string metadata_text;
    TraceEndOfStream eos{};
};

struct TraceStreamData {
    TraceFileHeader file_header{};
    std::vector<TelemetryEvent> events;
    std::vector<HdrSummary> hdr_summaries;
    std::vector<std::string> metadata_entries;
    bool saw_end_of_stream = false;
    TraceEndOfStream eos{};
    std::uint64_t chunks_read = 0U;
};

// CRC-32C-verifying reader for .ksharbin v1 trace files and fuzzable in-memory byte spans.
class KSHAR_API TraceReader {
public:
    TraceReader() noexcept = default;
    ~TraceReader();

    TraceReader(const TraceReader&) = delete;
    TraceReader& operator=(const TraceReader&) = delete;
    TraceReader(TraceReader&&) = delete;
    TraceReader& operator=(TraceReader&&) = delete;

    [[nodiscard]] StatusCode open(std::string_view path);
    [[nodiscard]] StatusCode open_memory(const std::uint8_t* data, std::size_t size);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept;
    [[nodiscard]] const TraceFileHeader& file_header() const noexcept;

    [[nodiscard]] StatusCode next_chunk(TraceChunk& out_chunk, bool& out_eof);
    [[nodiscard]] StatusCode read_all(TraceStreamData& out_stream);

    [[nodiscard]] std::uint64_t events_read() const noexcept;
    [[nodiscard]] std::uint64_t chunks_read() const noexcept;

private:
    enum class ReadStatus : std::uint8_t {
        Ok = 0,
        ExactEof = 1,
        ShortOrError = 2,
    };

    [[nodiscard]] StatusCode parse_and_validate_header();
    [[nodiscard]] ReadStatus read_exact_bytes(std::uint8_t* dst, std::size_t count) noexcept;
    [[nodiscard]] bool at_stream_end() noexcept;

    std::FILE* file_ = nullptr;
    const std::uint8_t* memory_data_ = nullptr;
    std::size_t memory_size_ = 0U;
    std::size_t memory_offset_ = 0U;
    bool open_ = false;
    bool saw_eos_ = false;
    TraceFileHeader file_header_{};
    std::uint64_t expected_chunk_seq_ = 0U;
    std::uint64_t events_read_ = 0U;
    std::uint64_t chunks_read_ = 0U;
    std::vector<std::uint8_t> wire_scratch_;
};

inline constexpr std::array<std::uint8_t, 4> kIpcFrameMagic{'K', 'I', 'P', 'C'};
inline constexpr std::uint16_t kIpcProtocolVersion = 1U;
inline constexpr std::size_t kIpcFrameHeaderBytes = 28U;
inline constexpr std::uint32_t kMaxIpcFramePayloadBytes = 4U * 1024U * 1024U;
inline constexpr std::size_t kDefaultIpcDecoderMaxBytes = 8U * 1024U * 1024U;

enum class IpcFrameKind : std::uint16_t {
    EventsBatch = 1U,
    HdrSummary = 2U,
    Heartbeat = 3U,
    ControlAck = 4U,
};

struct IpcDecodedFrame {
    IpcFrameKind kind = IpcFrameKind::EventsBatch;
    std::uint64_t sequence = 0U;
    std::vector<TelemetryEvent> events;
    HdrSummary hdr_summary{};
    std::uint64_t heartbeat_timestamp_ns = 0U;
    std::uint32_t ack_code = 0U;
};

using IpcEmitFn = StatusCode (*)(const std::uint8_t* frame_bytes, std::size_t frame_len,
                                 void* user_ctx);

// Stateless little-endian wire encoder for localhost telemetry IPC frames and NDJSON lines.
class KSHAR_API IpcFrameEncoder {
public:
    [[nodiscard]] static StatusCode encode_events(const TelemetryEvent* events, std::size_t count,
                                                  std::uint64_t sequence,
                                                  std::vector<std::uint8_t>& out_frame);
    [[nodiscard]] static StatusCode encode_hdr_summary(const HdrSummary& summary,
                                                       std::uint64_t sequence,
                                                       std::vector<std::uint8_t>& out_frame);
    [[nodiscard]] static StatusCode encode_heartbeat(std::uint64_t timestamp_ns,
                                                     std::uint64_t sequence,
                                                     std::vector<std::uint8_t>& out_frame);
    [[nodiscard]] static StatusCode encode_control_ack(std::uint32_t ack_code,
                                                       std::uint64_t sequence,
                                                       std::vector<std::uint8_t>& out_frame);
    [[nodiscard]] static std::string format_event_ndjson(const TelemetryEvent& event);
};

// Bounded incremental CRC-32C-verifying decoder for chunked localhost IPC telemetry streams.
class KSHAR_API IpcFrameDecoder {
public:
    explicit IpcFrameDecoder(std::size_t max_buffer_bytes = kDefaultIpcDecoderMaxBytes) noexcept;

    [[nodiscard]] StatusCode feed(const std::uint8_t* data, std::size_t len);
    [[nodiscard]] StatusCode next_frame(IpcDecodedFrame& out_frame, bool& out_need_more);
    void reset() noexcept;

    [[nodiscard]] std::size_t buffered_bytes() const noexcept;

private:
    void compact_if_needed() noexcept;

    std::size_t max_buffer_bytes_ = kDefaultIpcDecoderMaxBytes;
    std::vector<std::uint8_t> buffer_;
    std::size_t read_offset_ = 0U;
};

[[nodiscard]] KSHAR_API StatusCode drain_spsc_to_ipc(SpscRingBuffer& ring,
                                                     std::size_t max_events,
                                                     std::uint64_t& next_sequence,
                                                     IpcEmitFn emit_fn, void* user_ctx,
                                                     std::size_t& out_drained);

[[nodiscard]] KSHAR_API StatusCode drain_mpsc_to_ipc(MpscRingBuffer& ring,
                                                     std::size_t max_events,
                                                     std::uint64_t& next_sequence,
                                                     IpcEmitFn emit_fn, void* user_ctx,
                                                     std::size_t& out_drained);

} // namespace kshar::telemetry
