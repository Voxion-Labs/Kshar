// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"
#include "kshar/plugin_abi.hpp"
#include "kshar/stress.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace kshar::cli {

void print_help() {
    std::printf(
        "kshar-cli v%s - Bare-metal C++20 fault injection, hardware stress, and trace runner\n"
        "\n"
        "Usage: kshar-cli <subcommand> [options]\n"
        "\n"
        "Subcommands:\n"
        "  info     Probe CPU topology, cache hierarchy, clock calibration, and host sensors\n"
        "  fault    Execute seeded fault injection campaign on a host memory tensor\n"
        "  stress   Run deterministic hardware contention / bandwidth stress kernel\n"
        "  trace    Inspect and CRC-32C verify a .ksharbin v1 binary trace file\n"
        "  plugin   Dynamically load and execute a native C++20 Kshar plugin (.so/.dll/.dylib)\n"
        "\n"
        "Common options:\n"
        "  --json              Emit single-line JSON metrics\n"
        "  --seed <u64>        Deterministic seed (default 0x517CC1B727220A95)\n"
        "  --trace <path>      Write CRC-32C protected .ksharbin telemetry trace\n",
        core_build_version());
}

void print_topology(const hal::TopologyInfo& topo, const hal::TimerCalibration& cal,
                    const hal::SystemTelemetrySnapshot& sensors, bool json) {
    if (json) {
        std::printf(
            "{\"version\":\"%s\",\"os\":\"%s\",\"arch\":\"%s\",\"logical_cores\":%u,"
            "\"physical_cores\":%u,\"numa_nodes\":%u,\"page_size\":%u,\"cache_line\":%u,"
            "\"l1d_bytes\":%llu,\"l2_bytes\":%llu,\"l3_bytes\":%llu,\"has_avx2\":%s,"
            "\"has_neon\":%s,\"clock\":\"%s\",\"ticks_per_sec\":%llu,\"rss_bytes\":%llu}\n",
            core_build_version(), topo.os_name.c_str(), topo.arch_name.c_str(),
            topo.logical_cores, topo.physical_cores, topo.numa_nodes, topo.page_size_bytes,
            topo.cache_line_bytes, static_cast<unsigned long long>(topo.l1d_bytes),
            static_cast<unsigned long long>(topo.l2_bytes),
            static_cast<unsigned long long>(topo.l3_bytes), topo.has_avx2 ? "true" : "false",
            topo.has_neon ? "true" : "false", hal::clock_source_name(cal.source),
            static_cast<unsigned long long>(cal.ticks_per_sec),
            static_cast<unsigned long long>(sensors.process_rss_bytes));
        return;
    }
    std::printf("Kshar Core v%s (%s / %s)\n", core_build_version(), topo.os_name.c_str(),
                topo.arch_name.c_str());
    std::printf("  Cores   : %u logical / %u physical (%u NUMA)\n", topo.logical_cores,
                topo.physical_cores, topo.numa_nodes);
    std::printf("  Caches  : L1D=%llu B, L2=%llu B, L3=%llu B (line=%u B, page=%u B)\n",
                static_cast<unsigned long long>(topo.l1d_bytes),
                static_cast<unsigned long long>(topo.l2_bytes),
                static_cast<unsigned long long>(topo.l3_bytes), topo.cache_line_bytes,
                topo.page_size_bytes);
    std::printf("  SIMD    : AVX2=%s, NEON=%s\n", topo.has_avx2 ? "yes" : "no",
                topo.has_neon ? "yes" : "no");
    std::printf("  Timer   : %s (%llu Hz)\n", hal::clock_source_name(cal.source),
                static_cast<unsigned long long>(cal.ticks_per_sec));
}

void print_fault_report(const fault::FaultReport& rep, bool json) {
    if (json) {
        std::printf(
            "{\"status\":\"%s\",\"total_elements\":%llu,\"elements_mutated\":%llu,"
            "\"bits_flipped\":%llu,\"nan_inf_induced\":%llu,\"subnormals_induced\":%llu,"
            "\"elapsed_ns\":%llu}\n",
            status_message(rep.status), static_cast<unsigned long long>(rep.total_elements),
            static_cast<unsigned long long>(rep.elements_mutated),
            static_cast<unsigned long long>(rep.bits_flipped),
            static_cast<unsigned long long>(rep.nan_inf_induced),
            static_cast<unsigned long long>(rep.subnormals_induced),
            static_cast<unsigned long long>(rep.elapsed_ns));
        return;
    }
    std::printf("Fault Campaign Status : %s\n", status_message(rep.status));
    std::printf("  Elements Mutated    : %llu / %llu\n",
                static_cast<unsigned long long>(rep.elements_mutated),
                static_cast<unsigned long long>(rep.total_elements));
    std::printf("  Bits Flipped        : %llu\n",
                static_cast<unsigned long long>(rep.bits_flipped));
    std::printf("  NaN/Inf Induced     : %llu\n",
                static_cast<unsigned long long>(rep.nan_inf_induced));
    std::printf("  Subnormals Induced  : %llu\n",
                static_cast<unsigned long long>(rep.subnormals_induced));
    std::printf("  Elapsed             : %llu ns\n",
                static_cast<unsigned long long>(rep.elapsed_ns));
}

void print_stress_result(const stress::StressResult& res, bool json) {
    if (json) {
        std::printf(
            "{\"status\":\"%s\",\"kind\":%u,\"threads\":%u,\"total_ops\":%llu,"
            "\"bytes_touched\":%llu,\"elapsed_ns\":%llu,\"ops_per_sec\":%.2f,"
            "\"ns_per_op\":%.3f,\"bandwidth_gbps\":%.3f,\"checksum\":%llu}\n",
            status_message(res.status), static_cast<unsigned int>(res.kind), res.threads_used,
            static_cast<unsigned long long>(res.total_ops),
            static_cast<unsigned long long>(res.bytes_touched),
            static_cast<unsigned long long>(res.elapsed_ns), res.ops_per_sec, res.ns_per_op,
            res.bandwidth_gbps, static_cast<unsigned long long>(res.checksum));
        return;
    }
    std::printf("Stress Kernel Status : %s (threads=%u)\n", status_message(res.status),
                res.threads_used);
    std::printf("  Total Ops          : %llu (%.2f ops/s, %.3f ns/op)\n",
                static_cast<unsigned long long>(res.total_ops), res.ops_per_sec, res.ns_per_op);
    std::printf("  Bytes Touched      : %llu (%.3f GB/s)\n",
                static_cast<unsigned long long>(res.bytes_touched), res.bandwidth_gbps);
    std::printf("  Checksum           : 0x%016llx\n",
                static_cast<unsigned long long>(res.checksum));
}

void print_trace_summary(const telemetry::TraceStreamData& stream, std::size_t event_limit,
                         bool json) {
    if (json) {
        std::printf(
            "{\"format_major\":%u,\"format_minor\":%u,\"campaign_seed\":%llu,\"run_id\":%llu,"
            "\"chunks\":%llu,\"events\":%zu,\"hdr_summaries\":%zu,\"metadata_entries\":%zu,"
            "\"saw_eos\":%s}\n",
            stream.file_header.format_major, stream.file_header.format_minor,
            static_cast<unsigned long long>(stream.file_header.campaign_seed),
            static_cast<unsigned long long>(stream.file_header.run_id),
            static_cast<unsigned long long>(stream.chunks_read), stream.events.size(),
            stream.hdr_summaries.size(), stream.metadata_entries.size(),
            stream.saw_end_of_stream ? "true" : "false");
        return;
    }
    std::printf("Trace Header : ksharbin v%u.%u (seed=%llu, run_id=%llu)\n",
                stream.file_header.format_major, stream.file_header.format_minor,
                static_cast<unsigned long long>(stream.file_header.campaign_seed),
                static_cast<unsigned long long>(stream.file_header.run_id));
    std::printf("  Chunks=%llu Events=%zu Summaries=%zu Metadata=%zu EOS=%s\n",
                static_cast<unsigned long long>(stream.chunks_read), stream.events.size(),
                stream.hdr_summaries.size(), stream.metadata_entries.size(),
                stream.saw_end_of_stream ? "complete" : "truncated");
    const std::size_t shown = std::min<std::size_t>(event_limit, stream.events.size());
    for (std::size_t i = 0U; i < shown; ++i) {
        const telemetry::TelemetryEvent& ev = stream.events[i];
        std::printf("    [%zu] kind=%u seq=%llu metric=%.6g\n", i,
                    static_cast<unsigned int>(ev.kind), static_cast<unsigned long long>(ev.seq),
                    ev.metric_value);
    }
}

void print_plugin_stats(const char* plugin_id, StatusCode rc,
                        const plugins::PluginExecutionStats& stats, bool json) {
    if (json) {
        std::printf(
            "{\"plugin_id\":\"%s\",\"status\":\"%s\",\"ops\":%llu,\"bytes\":%llu,"
            "\"elapsed_ns\":%llu,\"digest\":%llu,\"metric_value\":%.6f}\n",
            plugin_id, status_message(rc), static_cast<unsigned long long>(stats.ops_completed),
            static_cast<unsigned long long>(stats.bytes_touched),
            static_cast<unsigned long long>(stats.elapsed_ns),
            static_cast<unsigned long long>(stats.digest), stats.metric_value);
        return;
    }
    std::printf("Plugin %s (%s): ops=%llu bytes=%llu digest=0x%016llx\n", plugin_id,
                status_message(rc), static_cast<unsigned long long>(stats.ops_completed),
                static_cast<unsigned long long>(stats.bytes_touched),
                static_cast<unsigned long long>(stats.digest));
}

} // namespace kshar::cli
