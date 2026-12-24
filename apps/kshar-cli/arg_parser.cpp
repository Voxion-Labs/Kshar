// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/stress.hpp"
#include "kshar/types.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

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

namespace {

[[nodiscard]] bool parse_u64(std::string_view text, std::uint64_t& out) noexcept {
    if (text.empty()) {
        return false;
    }
    const std::string owned(text);
    char* end_ptr = nullptr;
    errno = 0;
    const unsigned long long val = std::strtoull(owned.c_str(), &end_ptr, 0);
    if (errno != 0 || end_ptr == nullptr || *end_ptr != '\0') {
        return false;
    }
    out = static_cast<std::uint64_t>(val);
    return true;
}

[[nodiscard]] bool parse_f64(std::string_view text, double& out) noexcept {
    if (text.empty()) {
        return false;
    }
    const std::string owned(text);
    char* end_ptr = nullptr;
    errno = 0;
    const double val = std::strtod(owned.c_str(), &end_ptr);
    if (errno != 0 || end_ptr == nullptr || *end_ptr != '\0') {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] bool parse_fault_kind(std::string_view raw, fault::FaultKind& out) noexcept {
    if (raw == "bit_flip") {
        out = fault::FaultKind::BitFlip;
    } else if (raw == "stuck_zero") {
        out = fault::FaultKind::StuckAtZero;
    } else if (raw == "stuck_one") {
        out = fault::FaultKind::StuckAtOne;
    } else if (raw == "burst") {
        out = fault::FaultKind::Burst;
    } else if (raw == "precision_decay") {
        out = fault::FaultKind::PrecisionDecay;
    } else if (raw == "nan_cascade") {
        out = fault::FaultKind::NanCascade;
    } else if (raw == "subnormal_storm") {
        out = fault::FaultKind::SubnormalStorm;
    } else if (raw == "bit_rot") {
        out = fault::FaultKind::BitRot;
    } else if (raw == "reduction_scramble") {
        out = fault::FaultKind::ReductionScramble;
    } else {
        return false;
    }
    return true;
}

[[nodiscard]] bool parse_stress_kind(std::string_view raw, stress::StressKind& out) noexcept {
    if (raw == "false_sharing") {
        out = stress::StressKind::FalseSharing;
    } else if (raw == "lock_contention") {
        out = stress::StressKind::LockContention;
    } else if (raw == "cache_ladder") {
        out = stress::StressKind::CacheLadder;
    } else if (raw == "branch_misprediction") {
        out = stress::StressKind::BranchMisprediction;
    } else if (raw == "simd_throughput") {
        out = stress::StressKind::SimdThroughput;
    } else if (raw == "tlb_pressure") {
        out = stress::StressKind::TlbPressure;
    } else if (raw == "memory_bandwidth") {
        out = stress::StressKind::MemoryBandwidth;
    } else {
        return false;
    }
    return true;
}

[[nodiscard]] bool parse_dtype(std::string_view raw, DType& out) noexcept {
    if (raw == "f64") {
        out = DType::Float64;
    } else if (raw == "f32") {
        out = DType::Float32;
    } else if (raw == "f16") {
        out = DType::Float16;
    } else if (raw == "bf16") {
        out = DType::BFloat16;
    } else if (raw == "e4m3") {
        out = DType::Float8E4M3;
    } else if (raw == "e5m2") {
        out = DType::Float8E5M2;
    } else {
        return false;
    }
    return true;
}

[[nodiscard]] bool parse_region(std::string_view raw, fault::BitRegion& out) noexcept {
    if (raw == "any") {
        out = fault::BitRegion::Any;
    } else if (raw == "sign") {
        out = fault::BitRegion::Sign;
    } else if (raw == "exponent") {
        out = fault::BitRegion::Exponent;
    } else if (raw == "mantissa") {
        out = fault::BitRegion::Mantissa;
    } else {
        return false;
    }
    return true;
}

} // namespace

bool parse_cli_args(int argc, const char* const* argv, CliOptions& out_opts,
                    std::string& out_error) {
    out_opts = CliOptions{};
    out_error.clear();

    if (argc <= 1 || argv == nullptr) {
        out_opts.command = CliCommand::Help;
        return true;
    }

    const std::string_view first(argv[1]);
    int idx = 2;
    if (first == "--help" || first == "-h" || first == "help") {
        out_opts.command = CliCommand::Help;
        return true;
    }
    if (first == "--version" || first == "-V" || first == "version") {
        out_opts.command = CliCommand::Version;
        return true;
    }
    if (first == "info" || first == "doctor") {
        out_opts.command = CliCommand::Info;
    } else if (first == "fault") {
        out_opts.command = CliCommand::Fault;
    } else if (first == "stress" || first == "bench") {
        out_opts.command = CliCommand::Stress;
    } else if (first == "trace") {
        out_opts.command = CliCommand::Trace;
        if (idx < argc && argv[idx][0] != '-') {
            out_opts.trace_path = argv[idx++];
        }
    } else if (first == "plugin") {
        out_opts.command = CliCommand::Plugin;
        if (idx < argc && argv[idx][0] != '-') {
            out_opts.plugin_path = argv[idx++];
        }
    } else {
        out_error = "unknown subcommand: " + std::string(first);
        return false;
    }

    while (idx < argc) {
        const std::string_view flag(argv[idx++]);
        if (flag == "--json") {
            out_opts.json = true;
            continue;
        }
        if (flag == "--help" || flag == "-h") {
            out_opts.command = CliCommand::Help;
            return true;
        }

        if (idx >= argc) {
            out_error = "missing value for option: " + std::string(flag);
            return false;
        }
        const std::string_view val(argv[idx++]);

        if (flag == "--seed") {
            if (!parse_u64(val, out_opts.seed)) {
                out_error = "invalid --seed value";
                return false;
            }
        } else if (flag == "--numel") {
            if (!parse_u64(val, out_opts.numel) || out_opts.numel == 0U) {
                out_error = "invalid --numel value";
                return false;
            }
        } else if (flag == "--count") {
            if (!parse_u64(val, out_opts.target_count)) {
                out_error = "invalid --count value";
                return false;
            }
        } else if (flag == "--duration-ms") {
            if (!parse_u64(val, out_opts.duration_ms)) {
                out_error = "invalid --duration-ms value";
                return false;
            }
        } else if (flag == "--max-iters") {
            if (!parse_u64(val, out_opts.max_iterations)) {
                out_error = "invalid --max-iters value";
                return false;
            }
        } else if (flag == "--threads") {
            std::uint64_t t = 0U;
            if (!parse_u64(val, t) || t > 256U) {
                out_error = "invalid --threads value";
                return false;
            }
            out_opts.threads = static_cast<std::uint32_t>(t);
        } else if (flag == "--pattern") {
            std::uint64_t p = 0U;
            if (!parse_u64(val, p)) {
                out_error = "invalid --pattern value";
                return false;
            }
            out_opts.stress_pattern = static_cast<std::uint32_t>(p);
        } else if (flag == "--rate") {
            if (!parse_f64(val, out_opts.injection_rate)) {
                out_error = "invalid --rate value";
                return false;
            }
        } else if (flag == "--intensity") {
            if (!parse_f64(val, out_opts.intensity)) {
                out_error = "invalid --intensity value";
                return false;
            }
        } else if (flag == "--dtype") {
            if (!parse_dtype(val, out_opts.dtype)) {
                out_error = "unsupported --dtype value";
                return false;
            }
        } else if (flag == "--region") {
            if (!parse_region(val, out_opts.region)) {
                out_error = "invalid --region value";
                return false;
            }
        } else if (flag == "--kind") {
            if (out_opts.command == CliCommand::Fault) {
                if (!parse_fault_kind(val, out_opts.fault_kind)) {
                    out_error = "invalid fault --kind value";
                    return false;
                }
            } else if (out_opts.command == CliCommand::Stress) {
                if (!parse_stress_kind(val, out_opts.stress_kind)) {
                    out_error = "invalid stress --kind value";
                    return false;
                }
            } else if (out_opts.command == CliCommand::Plugin) {
                if (val == "stress") {
                    out_opts.plugin_stress_mode = true;
                } else if (val == "fault") {
                    out_opts.plugin_stress_mode = false;
                } else {
                    out_error = "invalid plugin --kind (expected fault|stress)";
                    return false;
                }
            }
        } else if (flag == "--trace") {
            out_opts.trace_path = std::string(val);
        } else if (flag == "--limit") {
            std::uint64_t lim = 0U;
            if (!parse_u64(val, lim)) {
                out_error = "invalid --limit value";
                return false;
            }
            out_opts.trace_limit = static_cast<std::size_t>(lim);
        } else {
            out_error = "unknown option: " + std::string(flag);
            return false;
        }
    }

    if (out_opts.command == CliCommand::Trace && out_opts.trace_path.empty()) {
        out_error = "trace command requires <path.ksharbin> or --trace <path>";
        return false;
    }
    if (out_opts.command == CliCommand::Plugin && out_opts.plugin_path.empty()) {
        out_error = "plugin command requires <library_path>";
        return false;
    }
    return true;
}

} // namespace kshar::cli
