// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"
#include "kshar/types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace {

using kshar::DType;
using kshar::StatusCode;
using kshar::TensorView;
using kshar::plugins::PluginDescriptor;
using kshar::plugins::PluginExecutionStats;
using kshar::plugins::PluginFaultRequest;
using kshar::plugins::PluginHostContext;
using kshar::plugins::PluginKind;

struct ExponentFaultState {
    PluginHostContext host{};
};

[[nodiscard]] std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

[[nodiscard]] double u64_to_unit_f64(std::uint64_t bits) noexcept {
    constexpr double kInvPow2_53 = 1.1102230246251565e-16;
    return static_cast<double>(bits >> 11U) * kInvPow2_53;
}

[[nodiscard]] std::byte* strided_elem_ptr(const TensorView& view, std::uint64_t linear_idx) noexcept {
    auto* base = static_cast<std::byte*>(view.data);
    if (view.ndim == 0U) {
        return base;
    }

    std::uint64_t rem = linear_idx;
    std::int64_t byte_offset = 0;
    for (std::size_t rev = static_cast<std::size_t>(view.ndim); rev > 0U; --rev) {
        const std::size_t dim = rev - 1U;
        const auto extent = static_cast<std::uint64_t>(view.shape[dim]);
        const std::uint64_t coord = rem % extent;
        rem /= extent;
        byte_offset += static_cast<std::int64_t>(coord) * view.byte_strides[dim];
    }
    return base + byte_offset;
}

StatusCode plugin_init(const PluginHostContext* host, void** out_state) {
    if (host == nullptr || out_state == nullptr ||
        host->struct_size < sizeof(PluginHostContext)) {
        return StatusCode::PluginAbiMismatch;
    }
    auto* state = new (std::nothrow) ExponentFaultState{};
    if (state == nullptr) {
        return StatusCode::MemoryLimitExceeded;
    }
    state->host = *host;
    *out_state = state;
    return StatusCode::Ok;
}

void plugin_shutdown(void* state) {
    delete static_cast<ExponentFaultState*>(state);
}

StatusCode plugin_fault_run(void* state, const PluginFaultRequest* req,
                            PluginExecutionStats* out_stats) {
    auto* plugin_state = static_cast<ExponentFaultState*>(state);
    if (plugin_state == nullptr || req == nullptr || out_stats == nullptr) {
        return StatusCode::InvalidArgument;
    }
    if (!req->tensor.is_valid()) {
        return StatusCode::InvalidArgument;
    }
    if (!req->tensor.writable) {
        return StatusCode::ReadOnlyBuffer;
    }
    if (req->tensor.dtype != DType::Float32 && req->tensor.dtype != DType::Float64) {
        return StatusCode::UnsupportedDType;
    }

    const std::int64_t numel_i64 = req->tensor.numel();
    if (numel_i64 < 0) {
        return StatusCode::InvalidStride;
    }
    const auto numel = static_cast<std::uint64_t>(numel_i64);
    const std::size_t elem_bytes = kshar::dtype_size_bytes(req->tensor.dtype);
    const double prob = std::clamp(req->intensity, 0.0, 1.0);

    const auto now_ns = [plugin_state]() noexcept -> std::uint64_t {
        return (plugin_state->host.monotonic_ns_fn != nullptr)
                   ? plugin_state->host.monotonic_ns_fn()
                   : 0U;
    };
    const std::uint64_t start_ns = now_ns();

    std::uint64_t mutated = 0U;
    std::uint64_t digest = 0U;
    for (std::uint64_t idx = 0U; idx < numel; ++idx) {
        const std::uint64_t h = splitmix64(req->seed ^ (idx * 0xD6E8FEB86659FD93ULL));
        if (u64_to_unit_f64(h) >= prob) {
            continue;
        }

        std::byte* ptr = strided_elem_ptr(req->tensor, idx);
        if (req->tensor.dtype == DType::Float32) {
            std::uint32_t bits = 0U;
            std::memcpy(&bits, ptr, sizeof(bits));
            const std::uint32_t exp_bit = 29U + static_cast<std::uint32_t>(h & 1U);
            bits ^= (std::uint32_t{1U} << exp_bit);
            std::memcpy(ptr, &bits, sizeof(bits));
            digest ^= static_cast<std::uint64_t>(bits);
        } else {
            std::uint64_t bits = 0U;
            std::memcpy(&bits, ptr, sizeof(bits));
            const std::uint32_t exp_bit = 61U + static_cast<std::uint32_t>(h & 1U);
            bits ^= (std::uint64_t{1U} << exp_bit);
            std::memcpy(ptr, &bits, sizeof(bits));
            digest ^= bits;
        }
        ++mutated;
    }

    const std::uint64_t end_ns = now_ns();
    out_stats->ops_completed = mutated;
    out_stats->bytes_touched = numel * static_cast<std::uint64_t>(elem_bytes);
    out_stats->elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_stats->digest = digest;
    out_stats->metric_value =
        (numel > 0U) ? (static_cast<double>(mutated) / static_cast<double>(numel)) : 0.0;
    return StatusCode::Ok;
}

const PluginDescriptor kDescriptor{
    .magic = kshar::plugins::kPluginAbiMagic,
    .struct_size = static_cast<std::uint32_t>(sizeof(PluginDescriptor)),
    .abi_major = kshar::plugins::kPluginAbiMajor,
    .abi_minor = kshar::plugins::kPluginAbiMinor,
    .kind = PluginKind::FaultModel,
    .flags = 0U,
    .reserved = 0U,
    .reserved2 = 0U,
    .plugin_id = "voxion.exponent_fault_sample",
    .name = "IEEE-754 High-Order Exponent Fault Sample",
    .version = "1.0.0",
    .author = "Voxion Labs",
    .init_fn = &plugin_init,
    .shutdown_fn = &plugin_shutdown,
    .fault_fn = &plugin_fault_run,
    .stress_fn = nullptr,
};

} // namespace

extern "C" KSHAR_PLUGIN_EXPORT const PluginDescriptor* kshar_plugin_entry() noexcept {
    return &kDescriptor;
}
