// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/types.hpp"

#include <cstddef>
#include <cstdint>

namespace kshar::fault {

struct FloatBitLayout {
    std::uint8_t total_bits = 0U;
    std::uint8_t sign_bits = 0U;
    std::uint8_t exponent_bits = 0U;
    std::uint8_t mantissa_bits = 0U;
    std::int32_t exponent_bias = 0;
    bool has_inf = false;
};

[[nodiscard]] constexpr FloatBitLayout float_bit_layout(DType dtype) noexcept {
    switch (dtype) {
    case DType::Float64:
        return FloatBitLayout{64U, 1U, 11U, 52U, 1023, true};
    case DType::Float32:
        return FloatBitLayout{32U, 1U, 8U, 23U, 127, true};
    case DType::Float16:
        return FloatBitLayout{16U, 1U, 5U, 10U, 15, true};
    case DType::BFloat16:
        return FloatBitLayout{16U, 1U, 8U, 7U, 127, true};
    case DType::Float8E4M3:
        return FloatBitLayout{8U, 1U, 4U, 3U, 7, false};
    case DType::Float8E5M2:
        return FloatBitLayout{8U, 1U, 5U, 2U, 15, true};
    case DType::Int32:
        return FloatBitLayout{32U, 1U, 0U, 0U, 0, false};
    case DType::Int16:
        return FloatBitLayout{16U, 1U, 0U, 0U, 0, false};
    case DType::Int8:
        return FloatBitLayout{8U, 1U, 0U, 0U, 0, false};
    case DType::UInt8:
        return FloatBitLayout{8U, 0U, 0U, 0U, 0, false};
    }
    return FloatBitLayout{};
}

[[nodiscard]] constexpr std::uint64_t dtype_bitmask(std::uint8_t width_bits) noexcept {
    if (width_bits >= 64U) {
        return ~0ULL;
    }
    if (width_bits == 0U) {
        return 0ULL;
    }
    return (1ULL << width_bits) - 1ULL;
}

enum class BitRegion : std::uint8_t {
    Any = 0,
    Sign = 1,
    Exponent = 2,
    Mantissa = 3,
    ExponentMsb = 4,
    MantissaMsb = 5,
    ExplicitBit = 6,
};

enum class FaultKind : std::uint8_t {
    BitFlip = 0,
    StuckAtZero = 1,
    StuckAtOne = 2,
    Burst = 3,
    PrecisionDecay = 4,
    NanCascade = 5,
    SubnormalStorm = 6,
    BitRot = 7,
    ReductionScramble = 8,
};

enum class RoundingMode : std::uint8_t {
    NearestEven = 0,
    TruncateZero = 1,
    Stochastic = 2,
};

struct BitFlipSpec {
    BitRegion region = BitRegion::Any;
    std::uint8_t explicit_bit_index = 0U;
    std::uint8_t bits_per_element = 1U;
    double injection_rate = 0.0;
    std::uint64_t target_count = 0U;
};

struct StuckBitSpec {
    BitRegion region = BitRegion::Any;
    std::uint8_t explicit_bit_index = 0U;
    bool stuck_to_one = false;
    std::uint64_t cell_count = 1U;
    double spatial_clustering = 0.0;
};

struct BurstFaultSpec {
    std::uint32_t burst_bit_width = 4U;
    std::uint32_t adjacent_elements = 1U;
    std::uint64_t burst_count = 1U;
    bool random_burst_mask = true;
};

struct PrecisionDecaySpec {
    DType simulated_dtype = DType::Float16;
    RoundingMode rounding = RoundingMode::NearestEven;
    double drift_scale = 1.0;
    bool flush_subnormals_to_zero = false;
};

struct SyntheticAnomalySpec {
    FaultKind kind = FaultKind::NanCascade;
    std::uint64_t target_count = 1U;
    double intensity = 1.0;
    bool quiet_nan = true;
    std::uint32_t tile_size = 8U;
};

struct FaultCampaignSpec {
    FaultKind kind = FaultKind::BitFlip;
    BitFlipSpec bit_flip{};
    StuckBitSpec stuck_bit{};
    BurstFaultSpec burst{};
    PrecisionDecaySpec decay{};
    SyntheticAnomalySpec anomaly{};
};

struct FaultReport {
    StatusCode status = StatusCode::Ok;
    std::uint64_t total_elements = 0U;
    std::uint64_t elements_mutated = 0U;
    std::uint64_t bits_flipped = 0U;
    std::uint64_t nan_inf_induced = 0U;
    std::uint64_t subnormals_induced = 0U;
    std::uint64_t elapsed_ns = 0U;
};

[[nodiscard]] KSHAR_API bool is_bits_nan_or_inf(std::uint64_t raw_bits, DType dtype) noexcept;
[[nodiscard]] KSHAR_API bool is_bits_subnormal(std::uint64_t raw_bits, DType dtype) noexcept;

[[nodiscard]] KSHAR_API StatusCode resolve_bit_mask(DType dtype, const BitFlipSpec& spec,
                                                    DeterministicRng& rng,
                                                    std::uint64_t& out_mask) noexcept;

[[nodiscard]] KSHAR_API StatusCode flip_element_bits(void* element_ptr, DType dtype,
                                                     std::uint64_t xor_mask,
                                                     bool* out_became_nan_or_inf = nullptr,
                                                     bool* out_became_subnormal = nullptr) noexcept;

[[nodiscard]] KSHAR_API StatusCode
inject_bitflip_scalar(void* element_ptr, DType dtype, const BitFlipSpec& spec,
                      DeterministicRng& rng, FaultReport* out_report = nullptr) noexcept;

using ElementTransformFn = StatusCode (*)(void* element_ptr, std::uint64_t linear_index,
                                          DType dtype, DeterministicRng& rng, const void* spec_ctx,
                                          FaultReport& report) noexcept;

[[nodiscard]] KSHAR_API StatusCode validate_writable_tensor(const TensorView& view,
                                                            std::uint64_t& out_numel) noexcept;

[[nodiscard]] KSHAR_API void* tensor_element_ptr(const TensorView& view,
                                                 std::uint64_t linear_index) noexcept;

[[nodiscard]] KSHAR_API StatusCode mutate_strided_tensor(const TensorView& view,
                                                         ElementTransformFn fn,
                                                         const void* spec_ctx,
                                                         DeterministicRng& rng,
                                                         FaultReport& out_report);

[[nodiscard]] KSHAR_API StatusCode inject_tensor_bitflips(const TensorView& view,
                                                          const BitFlipSpec& spec,
                                                          DeterministicRng& rng,
                                                          FaultReport& out_report);

[[nodiscard]] KSHAR_API StatusCode apply_stuck_bit_faults(const TensorView& view,
                                                          const StuckBitSpec& spec,
                                                          DeterministicRng& rng,
                                                          FaultReport& out_report);

[[nodiscard]] KSHAR_API StatusCode apply_burst_faults(const TensorView& view,
                                                      const BurstFaultSpec& spec,
                                                      DeterministicRng& rng,
                                                      FaultReport& out_report);

[[nodiscard]] KSHAR_API StatusCode apply_precision_decay(const TensorView& view,
                                                         const PrecisionDecaySpec& spec,
                                                         DeterministicRng& rng,
                                                         FaultReport& out_report);

[[nodiscard]] KSHAR_API StatusCode apply_synthetic_anomaly(const TensorView& view,
                                                           const SyntheticAnomalySpec& spec,
                                                           DeterministicRng& rng,
                                                           FaultReport& out_report);

[[nodiscard]] KSHAR_API StatusCode execute_fault_campaign(const TensorView& view,
                                                          const FaultCampaignSpec& spec,
                                                          DeterministicRng& rng,
                                                          FaultReport& out_report);

} // namespace kshar::fault
