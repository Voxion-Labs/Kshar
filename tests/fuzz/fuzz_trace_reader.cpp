// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using kshar::StatusCode;
    using kshar::telemetry::IpcDecodedFrame;
    using kshar::telemetry::IpcFrameDecoder;
    using kshar::telemetry::TraceChunk;
    using kshar::telemetry::TraceReader;
    using kshar::telemetry::TraceStreamData;

    // 1. Fuzz full-stream .ksharbin v1 validation and decoding.
    {
        TraceReader reader;
        if (reader.open_memory(data, size) == StatusCode::Ok) {
            TraceStreamData stream{};
            static_cast<void>(reader.read_all(stream));
        }
    }

    // 2. Fuzz chunk-by-chunk streaming cursor over .ksharbin v1 input.
    {
        TraceReader reader;
        if (reader.open_memory(data, size) == StatusCode::Ok) {
            TraceChunk chunk{};
            bool eof = false;
            while (reader.next_chunk(chunk, eof) == StatusCode::Ok && !eof) {
            }
        }
    }

    // 3. Fuzz incremental IPC frame assembly using arbitrary split boundaries.
    if (size > 0U && data != nullptr) {
        IpcFrameDecoder decoder(1024U * 1024U);
        const std::size_t step = static_cast<std::size_t>((data[0] & 31U) + 1U);
        std::size_t offset = 0U;
        IpcDecodedFrame frame{};
        while (offset < size) {
            const std::size_t chunk_len = std::min<std::size_t>(step, size - offset);
            if (decoder.feed(data + offset, chunk_len) != StatusCode::Ok) {
                break;
            }
            bool need_more = false;
            while (decoder.next_frame(frame, need_more) == StatusCode::Ok && !need_more) {
            }
            if (!need_more) {
                break;
            }
            offset += chunk_len;
        }
    }

    return 0;
}
