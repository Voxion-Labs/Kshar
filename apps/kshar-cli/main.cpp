// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"
#include "kshar/plugin_abi.hpp"
#include "kshar/stress.hpp"
#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"
#include "kshar/watchdog.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace kshar::cli {

enum class CliCommand : std::uint8_t {
    Help = 0,
    Version = 1,
    Info = 2,
    Fault = 3,
    Stress = 4,
    Trace = 5,
    Plugin = 6,
};

struct CliOptions {
    CliCommand command = CliCommand::Help;
    bool json = false;
    std::uint64_t seed = 0x517CC1B727220A95ULL;
    std::uint64_t numel = 1024U;
    std::uint64_t target_count = 8U;
    std::uint64_t duration_ms = 50U;
    std::uint64_t max_iterations = 4096U;
    std::uint32_t threads = 1U;
    std::uint32_t stress_pattern = 0U;
    double injection_rate = 0.0;
    double intensity = 1.0;
    DType dtype = DType::Float32;
    fault::BitRegion region = fault::BitRegion::Any;
    fault::FaultKind fault_kind = fault::FaultKind::BitFlip;
    stress::StressKind stress_kind = stress::StressKind::SimdThroughput;
    std::string trace_path;
    std::string plugin_path;
    bool plugin_stress_mode = false;
    std::size_t trace_limit = 16U;
};

bool parse_cli_args(int argc, const char* const* argv, CliOptions& out_opts,
                    std::string& out_error);
void print_help();
void print_topology(const hal::TopologyInfo& topo, const hal::TimerCalibration& cal,
                    const hal::SystemTelemetrySnapshot& sensors, bool json);
void print_fault_report(const fault::FaultReport& rep, bool json);
void print_stress_result(const stress::StressResult& res, bool json);
void print_trace_summary(const telemetry::TraceStreamData& stream, std::size_t event_limit,
                         bool json);
void print_plugin_stats(const char* plugin_id, StatusCode rc,
                        const plugins::PluginExecutionStats& stats, bool json);

namespace {

int run_fault_cmd(const CliOptions& opts) {
    const std::size_t count = static_cast<std::size_t>(opts.numel);
    const std::size_t elem_bytes = dtype_size_bytes(opts.dtype);
    std::vector<std::uint64_t> backing(((count * elem_bytes) + 7U) / 8U, 0ULL);
    if (opts.dtype == DType::Float32) {
        auto* fptr = reinterpret_cast<float*>(backing.data());
        for (std::size_t i = 0U; i < count; ++i) {
            fptr[i] = 1.0F + static_cast<float>(i & 63U) * 0.0625F;
        }
    } else if (opts.dtype == DType::Float64) {
        auto* dptr = reinterpret_cast<double*>(backing.data());
        for (std::size_t i = 0U; i < count; ++i) {
            dptr[i] = 1.0 + static_cast<double>(i & 63U) * 0.0625;
        }
    }

    TensorView tv{};
    tv.data = backing.data();
    tv.dtype = opts.dtype;
    tv.ndim = 1U;
    tv.writable = true;
    tv.shape[0] = static_cast<std::int64_t>(count);
    tv.byte_strides[0] = static_cast<std::int64_t>(elem_bytes);

    fault::FaultCampaignSpec spec{};
    spec.kind = opts.fault_kind;
    spec.bit_flip.region = opts.region;
    spec.bit_flip.injection_rate = opts.injection_rate;
    spec.bit_flip.target_count = opts.target_count;
    spec.stuck_bit.region = opts.region;
    spec.stuck_bit.stuck_to_one = (opts.fault_kind == fault::FaultKind::StuckAtOne);
    spec.stuck_bit.cell_count = opts.target_count;
    spec.burst.burst_count = opts.target_count;
    spec.decay.simulated_dtype = DType::Float16;
    spec.anomaly.kind = opts.fault_kind;
    spec.anomaly.target_count = opts.target_count;
    spec.anomaly.intensity = opts.intensity;

    DeterministicRng rng(opts.seed);
    fault::FaultReport rep{};
    const StatusCode rc = fault::execute_fault_campaign(tv, spec, rng, rep);
    print_fault_report(rep, opts.json);

    if (!opts.trace_path.empty()) {
        telemetry::TraceWriter writer;
        if (writer.open(opts.trace_path, opts.seed, 1ULL, hal::monotonic_ns()) == StatusCode::Ok) {
            telemetry::TelemetryEvent ev{};
            ev.timestamp_ns = hal::monotonic_ns();
            ev.run_id = 1ULL;
            ev.payload_u64 = rep.bits_flipped;
            ev.metric_value = static_cast<double>(rep.elements_mutated);
            ev.kind = telemetry::EventKind::FaultInjected;
            ev.status = static_cast<std::uint8_t>(rc);
            static_cast<void>(writer.write_event(ev));
            static_cast<void>(writer.close());
        }
    }
    return (rc == StatusCode::Ok) ? 0 : 1;
}

int run_stress_cmd(const CliOptions& opts) {
    stress::StressCommonConfig common{};
    common.threads = opts.threads;
    common.duration_ms = opts.duration_ms;
    common.max_iterations = opts.max_iterations;
    common.pin_threads = true;
    common.seed = opts.seed;

    engine::WatchdogPolicy wd_policy{};
    wd_policy.wall_timeout_ms = (opts.duration_ms > 0U) ? (opts.duration_ms + 10'000ULL) : 30'000ULL;
    engine::Watchdog watchdog(wd_policy);
    static_cast<void>(watchdog.start());

    stress::StressResult res{};
    StatusCode rc = StatusCode::InvalidArgument;
    switch (opts.stress_kind) {
    case stress::StressKind::FalseSharing: {
        stress::FalseSharingSpec s{};
        s.common = common;
        rc = stress::run_false_sharing(s, res, &watchdog);
        break;
    }
    case stress::StressKind::LockContention: {
        stress::LockContentionSpec s{};
        s.common = common;
        rc = stress::run_lock_contention(s, res, &watchdog);
        break;
    }
    case stress::StressKind::CacheLadder: {
        stress::CacheLadderSpec s{};
        s.common = common;
        rc = stress::run_cache_ladder(s, res, &watchdog);
        break;
    }
    case stress::StressKind::BranchMisprediction: {
        stress::BranchMispredictionSpec s{};
        s.common = common;
        rc = stress::run_branch_misprediction(s, res, &watchdog);
        break;
    }
    case stress::StressKind::SimdThroughput: {
        stress::SimdThroughputSpec s{};
        s.common = common;
        rc = stress::run_simd_throughput(s, res, &watchdog);
        break;
    }
    case stress::StressKind::TlbPressure: {
        stress::TlbPressureSpec s{};
        s.common = common;
        rc = stress::run_tlb_pressure(s, res, &watchdog);
        break;
    }
    case stress::StressKind::MemoryBandwidth: {
        stress::MemoryBandwidthSpec s{};
        s.common = common;
        s.pattern = opts.stress_pattern;
        rc = stress::run_memory_bandwidth(s, res, &watchdog);
        break;
    }
    }
    watchdog.stop();
    print_stress_result(res, opts.json);

    if (!opts.trace_path.empty()) {
        telemetry::TraceWriter writer;
        if (writer.open(opts.trace_path, opts.seed, 1ULL, hal::monotonic_ns()) == StatusCode::Ok) {
            telemetry::TelemetryEvent ev{};
            ev.timestamp_ns = hal::monotonic_ns();
            ev.run_id = 1ULL;
            ev.payload_u64 = res.total_ops;
            ev.metric_value = res.ops_per_sec;
            ev.kind = telemetry::EventKind::StressSample;
            ev.status = static_cast<std::uint8_t>(rc);
            static_cast<void>(writer.write_event(ev));
            static_cast<void>(writer.close());
        }
    }
    return (rc == StatusCode::Ok) ? 0 : 1;
}

int run_trace_cmd(const CliOptions& opts) {
    telemetry::TraceReader reader;
    const StatusCode open_rc = reader.open(opts.trace_path);
    if (open_rc != StatusCode::Ok) {
        std::fprintf(stderr, "kshar-cli trace error: %s\n", status_message(open_rc));
        return 1;
    }
    telemetry::TraceStreamData stream{};
    const StatusCode read_rc = reader.read_all(stream);
    if (read_rc != StatusCode::Ok) {
        std::fprintf(stderr, "kshar-cli trace verify failed: %s\n", status_message(read_rc));
        return 1;
    }
    print_trace_summary(stream, opts.trace_limit, opts.json);
    return 0;
}

int run_plugin_cmd(const CliOptions& opts) {
    plugins::PluginRegistry reg;
    std::string plugin_id;
    std::string err;
    const StatusCode load_rc = plugins::load_native_plugin(reg, opts.plugin_path, &plugin_id, &err);
    if (load_rc != StatusCode::Ok) {
        std::fprintf(stderr, "kshar-cli plugin load error (%s): %s\n", status_message(load_rc),
                     err.c_str());
        return 1;
    }

    plugins::PluginExecutionStats stats{};
    StatusCode exec_rc = StatusCode::InvalidArgument;
    if (opts.plugin_stress_mode) {
        plugins::PluginStressRequest req{};
        req.threads = opts.threads;
        req.duration_ms = opts.duration_ms;
        req.max_iterations = opts.max_iterations;
        req.seed = opts.seed;
        exec_rc = reg.execute_stress(plugin_id, req, stats);
    } else {
        std::vector<float> buf(static_cast<std::size_t>(opts.numel), 1.5F);
        plugins::PluginFaultRequest req{};
        req.tensor.data = buf.data();
        req.tensor.dtype = DType::Float32;
        req.tensor.ndim = 1U;
        req.tensor.writable = true;
        req.tensor.shape[0] = static_cast<std::int64_t>(buf.size());
        req.tensor.byte_strides[0] = static_cast<std::int64_t>(sizeof(float));
        req.seed = opts.seed;
        req.intensity = opts.intensity;
        exec_rc = reg.execute_fault(plugin_id, req, stats);
    }
    print_plugin_stats(plugin_id.c_str(), exec_rc, stats, opts.json);
    return (exec_rc == StatusCode::Ok) ? 0 : 1;
}

} // namespace

} // namespace kshar::cli

int main(int argc, char** argv) {
    kshar::cli::CliOptions opts{};
    std::string err;
    if (!kshar::cli::parse_cli_args(argc, argv, opts, err)) {
        std::fprintf(stderr, "kshar-cli argument error: %s\n", err.c_str());
        return 2;
    }

    switch (opts.command) {
    case kshar::cli::CliCommand::Help:
        kshar::cli::print_help();
        return 0;
    case kshar::cli::CliCommand::Version:
        std::printf("kshar-cli %s\n", kshar::core_build_version());
        return 0;
    case kshar::cli::CliCommand::Info: {
        const auto topo = kshar::hal::probe_topology();
        const auto cal = kshar::hal::timer_calibration();
        const auto sensors = kshar::hal::sample_system_sensors();
        kshar::cli::print_topology(topo, cal, sensors, opts.json);
        return 0;
    }
    case kshar::cli::CliCommand::Fault:
        return kshar::cli::run_fault_cmd(opts);
    case kshar::cli::CliCommand::Stress:
        return kshar::cli::run_stress_cmd(opts);
    case kshar::cli::CliCommand::Trace:
        return kshar::cli::run_trace_cmd(opts);
    case kshar::cli::CliCommand::Plugin:
        return kshar::cli::run_plugin_cmd(opts);
    }
    return 0;
}
