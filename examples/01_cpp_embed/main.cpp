// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/kshar.hpp"
#include "kshar/stress.hpp"
#include "kshar/telemetry.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

int main() {
    using namespace kshar;

    const hal::TopologyInfo topo = hal::probe_topology();
    std::printf("embed_example cores=%u os=%s arch=%s\n", topo.logical_cores,
                topo.os_name.c_str(), topo.arch_name.c_str());

    std::array<float, 32> weights{};
    weights.fill(1.0F);
    TensorView tv{};
    tv.data = weights.data();
    tv.dtype = DType::Float32;
    tv.ndim = 1U;
    tv.writable = true;
    tv.shape[0] = static_cast<std::int64_t>(weights.size());
    tv.byte_strides[0] = static_cast<std::int64_t>(sizeof(float));

    fault::FaultCampaignSpec fspec{};
    fspec.kind = fault::FaultKind::BitFlip;
    fspec.bit_flip.region = fault::BitRegion::Mantissa;
    fspec.bit_flip.target_count = 4U;

    DeterministicRng rng(0x12345ULL);
    fault::FaultReport report{};
    if (fault::execute_fault_campaign(tv, fspec, rng, report) != StatusCode::Ok) {
        std::fprintf(stderr, "Fault campaign failed\n");
        return 1;
    }

    stress::SimdThroughputSpec sspec{};
    sspec.common.threads = 1U;
    sspec.common.duration_ms = 0U;
    sspec.common.max_iterations = 2048U;
    sspec.common.pin_threads = false;
    sspec.vector_elements = 512U;
    stress::StressResult sres{};
    if (stress::run_simd_throughput(sspec, sres, nullptr) != StatusCode::Ok) {
        std::fprintf(stderr, "SIMD throughput failed\n");
        return 1;
    }

    std::vector<std::uint8_t> trace_bytes;
    telemetry::TraceWriter writer(8U);
    if (writer.open_memory(&trace_bytes, 0x12345ULL, 1ULL) != StatusCode::Ok) {
        return 1;
    }
    telemetry::TelemetryEvent ev{};
    ev.kind = telemetry::EventKind::FaultInjected;
    ev.payload_u64 = report.bits_flipped;
    ev.metric_value = sres.ops_per_sec;
    if (writer.write_event(ev) != StatusCode::Ok || writer.close() != StatusCode::Ok) {
        return 1;
    }

    telemetry::TraceReader reader;
    telemetry::TraceStreamData stream{};
    if (reader.open_memory(trace_bytes.data(), trace_bytes.size()) != StatusCode::Ok ||
        reader.read_all(stream) != StatusCode::Ok) {
        return 1;
    }

    std::printf("embed_example mutated=%llu stress_ops=%llu trace_events=%zu\n",
                static_cast<unsigned long long>(report.elements_mutated),
                static_cast<unsigned long long>(sres.total_ops), stream.events.size());
    return 0;
}
