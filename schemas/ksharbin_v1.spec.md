# `.ksharbin` Binary Trace Format Specification (v1.0)

Version: `1.0`  
Magic: `KSHBIN01` (`8` bytes)  
Byte Order: Little-Endian (`uint16_t`, `uint32_t`, `uint64_t`, IEEE-754 `float64`)  
Integrity Checksum: CRC-32C (Castagnoli, reflected polynomial `0x82F63B78`)

---

## 1. Stream Layout

A `.ksharbin` v1 trace stream consists of a fixed `64`-byte file header followed by zero or more self-contained checksummed chunks and terminated cleanly by an `EndOfStream` chunk:

```text
+-------------------------------------------------------------------+
| TraceFileHeader (64 bytes, CRC-32C protected)                     |
+-------------------------------------------------------------------+
| Chunk 0: TraceChunkHeader (32 bytes) + Payload (N bytes)          |
| Chunk 1: TraceChunkHeader (32 bytes) + Payload (M bytes)          |
| ...                                                               |
| Chunk K: EndOfStream (chunk_type=4, 32-byte header + 16B payload) |
+-------------------------------------------------------------------+
```

If execution aborts unexpectedly before `EndOfStream` is flushed, any completely written preceding chunks remain independently readable and integrity-verified by `TraceReader`.

---

## 2. File Header (`64` bytes fixed)

| Byte Offset | Size | Type | Field | Description |
| --- | --- | --- | --- | --- |
| `0..8` | `8` | `uint8[8]` | `magic` | ASCII `KSHBIN01` (`0x4B,0x53,0x48,0x42,0x49,0x4E,0x30,0x31`) |
| `8..10` | `2` | `uint16` | `format_major` | Major format version (`1`) |
| `10..12` | `2` | `uint16` | `format_minor` | Minor format version (`0`) |
| `12..16` | `4` | `uint32` | `flags` | Bit `0` (`0x1`): little-endian wire encoding; bits `1..31`: `0` |
| `16..24` | `8` | `uint64` | `campaign_seed` | Deterministic campaign root seed |
| `24..32` | `8` | `uint64` | `run_id` | Run identifier within the campaign |
| `32..40` | `8` | `uint64` | `created_unix_ns` | Stream creation timestamp (nanoseconds, or `0`) |
| `40..44` | `4` | `uint32` | `header_size` | Header size in bytes (`64`) |
| `44..48` | `4` | `uint32` | `event_record_size` | Wire size per `TelemetryEvent` (`64`) |
| `48..56` | `8` | `uint64` | `reserved` | Reserved (`0`) |
| `56..60` | `4` | `uint32` | `header_crc32c` | CRC-32C over header bytes `[0..56)` |
| `60..64` | `4` | `uint32` | `reserved_tail` | Reserved (`0`) |

Readers MUST reject any header with mismatched `magic`, unsupported `format_major != 1`, `header_size != 64`, `event_record_size != 64`, or CRC-32C mismatch.

---

## 3. Chunk Header (`32` bytes fixed)

| Byte Offset | Size | Type | Field | Description |
| --- | --- | --- | --- | --- |
| `0..4` | `4` | `uint8[4]` | `chunk_magic` | ASCII `KCHK` (`0x4B,0x43,0x48,0x4B`) |
| `4..6` | `2` | `uint16` | `chunk_type` | `1=Events`, `2=HdrSummary`, `3=MetadataText`, `4=EndOfStream` |
| `6..8` | `2` | `uint16` | `chunk_flags` | Reserved (`0`) |
| `8..12` | `4` | `uint32` | `record_count` | Number of logical records in payload |
| `12..16` | `4` | `uint32` | `payload_bytes` | Payload byte length (`<= 16 MiB` = `16,777,216`) |
| `16..24` | `8` | `uint64` | `chunk_seq` | Strict monotonic chunk index starting at `0` |
| `24..28` | `4` | `uint32` | `payload_crc32c` | CRC-32C over `payload_bytes` of payload |
| `28..32` | `4` | `uint32` | `header_crc32c` | CRC-32C over chunk header bytes `[0..28)` |

Safety invariants enforced prior to payload allocation:
1. Verify `chunk_magic == "KCHK"`.
2. Verify `header_crc32c` over bytes `[0..28)`.
3. Enforce `payload_bytes <= 16,777,216` bytes (`kMaxTraceChunkBytes`).
4. Enforce `chunk_seq` matches the expected next sequential chunk index.
5. Verify payload integrity against `payload_crc32c` before parsing payload contents.

---

## 4. Chunk Payloads

### 4.1 `Events` (`chunk_type = 1`)
- Invariant: `payload_bytes == record_count * 64`.
- Each `64`-byte `TelemetryEvent` record is encoded in little-endian wire order:
  - `0..8`: `timestamp_ns` (`uint64`)
  - `8..16`: `run_id` (`uint64`)
  - `16..24`: `op_id` (`uint64`)
  - `24..32`: `payload_u64` (`uint64`)
  - `32..40`: `metric_value` (`float64` IEEE-754 bit pattern)
  - `40..44`: `worker_id` (`uint32`)
  - `44..48`: `target_id` (`uint32`)
  - `48..52`: `flags` (`uint32`)
  - `52..53`: `kind` (`uint8`, `EventKind`)
  - `53..54`: `status` (`uint8`, `StatusCode`)
  - `54..56`: `reserved` (`uint16`)
  - `56..64`: `seq` (`uint64`)

### 4.2 `HdrSummary` (`chunk_type = 2`)
- Invariant: `record_count == 1`, `payload_bytes == 80`.
- Encodes ten `8`-byte little-endian fields in sequence:
  `total_count (u64)`, `min_value (u64)`, `max_value (u64)`, `mean (f64)`, `stddev (f64)`, `p50 (f64)`, `p95 (f64)`, `p99 (f64)`, `p99_9 (f64)`, `p99_99 (f64)`.

### 4.3 `MetadataText` (`chunk_type = 3`)
- Invariant: `record_count == 1`, `payload_bytes <= 1,048,576`.
- UTF-8 encoded experiment metadata (TOML/JSON/key-value annotations).

### 4.4 `EndOfStream` (`chunk_type = 4`)
- Invariant: `record_count == 0`, `payload_bytes == 16`.
- Payload:
  - `0..8`: `total_events_written` (`uint64`)
  - `8..16`: `total_chunks_written` (`uint64`, including this `EndOfStream` chunk)
