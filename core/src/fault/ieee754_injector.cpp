// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace kshar::fault {

namespace {

[[nodiscard]] constexpr std::uint64_t width_bitmask(std::uint8_t width_bits) noexcept {
    if (width_bits >= 64U) {
        return ~0ULL;
    }
    if (width_bits == 0U) {
        return 0ULL;
    }
    return (1ULL << width_bits) - 1ULL;
}

[[nodiscard]] StatusCode resolve_region_bounds(DType dtype, const BitFlipSpec& spec,
                                               std::uint8_t& out_lo,
                                               std::uint8_t& out_hi) noexcept {
    const FloatBitLayout layout = float_bit_layout(dtype);
    if (layout.total_bits == 0U) {
        return StatusCode::UnsupportedDType;
    }

    switch (spec.region) {
    case BitRegion::Any:
        out_lo = 0U;
        out_hi = layout.total_bits;
        return StatusCode::Ok;
    case BitRegion::Sign:
        if (layout.sign_bits == 0U) {
            return StatusCode::UnsupportedDType;
        }
        out_lo = static_cast<std::uint8_t>(layout.total_bits - 1U);
        out_hi = layout.total_bits;
        return StatusCode::Ok;
    case BitRegion::Exponent:
        if (!dtype_is_floating(dtype) || layout.exponent_bits == 0U) {
            return StatusCode::UnsupportedDType;
        }
        out_lo = layout.mantissa_bits;
        out_hi = static_cast<std::uint8_t>(layout.mantissa_bits + layout.exponent_bits);
        return StatusCode::Ok;
    case BitRegion::Mantissa:
        if (!dtype_is_floating(dtype) || layout.mantissa_bits == 0U) {
            return StatusCode::UnsupportedDType;
        }
        out_lo = 0U;
        out_hi = layout.mantissa_bits;
        return StatusCode::Ok;
    case BitRegion::ExponentMsb:
        if (!dtype_is_floating(dtype) || layout.exponent_bits == 0U) {
            return StatusCode::UnsupportedDType;
        }
        out_lo = static_cast<std::uint8_t>(layout.mantissa_bits + layout.exponent_bits - 1U);
        out_hi = static_cast<std::uint8_t>(layout.mantissa_bits + layout.exponent_bits);
        return StatusCode::Ok;
    case BitRegion::MantissaMsb:
        if (!dtype_is_floating(dtype) || layout.mantissa_bits == 0U) {
            return StatusCode::UnsupportedDType;
        }
        out_lo = static_cast<std::uint8_t>(layout.mantissa_bits - 1U);
        out_hi = layout.mantissa_bits;
        return StatusCode::Ok;
    case BitRegion::ExplicitBit:
        if (spec.explicit_bit_index >= layout.total_bits) {
            return StatusCode::OutOfBounds;
        }
        out_lo = spec.explicit_bit_index;
        out_hi = static_cast<std::uint8_t>(spec.explicit_bit_index + 1U);
        return StatusCode::Ok;
    }

    return StatusCode::InvalidArgument;
}

} // namespace

bool is_bits_nan_or_inf(std::uint64_t raw_bits, DType dtype) noexcept {
    if (!dtype_is_floating(dtype)) {
        return false;
    }
    const FloatBitLayout layout = float_bit_layout(dtype);
    const std::uint64_t masked = raw_bits & width_bitmask(layout.total_bits);
    const std::uint64_t exp_mask = (1ULL << layout.exponent_bits) - 1ULL;
    const std::uint64_t mant_mask = (1ULL << layout.mantissa_bits) - 1ULL;
    const std::uint64_t exp_bits = (masked >> layout.mantissa_bits) & exp_mask;
    const std::uint64_t mant_bits = masked & mant_mask;

    if (dtype == DType::Float8E4M3) {
        return (exp_bits == exp_mask) && (mant_bits == mant_mask);
    }
    return exp_bits == exp_mask;
}

bool is_bits_subnormal(std::uint64_t raw_bits, DType dtype) noexcept {
    if (!dtype_is_floating(dtype)) {
        return false;
    }
    const FloatBitLayout layout = float_bit_layout(dtype);
    const std::uint64_t masked = raw_bits & width_bitmask(layout.total_bits);
    const std::uint64_t exp_mask = (1ULL << layout.exponent_bits) - 1ULL;
    const std::uint64_t mant_mask = (1ULL << layout.mantissa_bits) - 1ULL;
    const std::uint64_t exp_bits = (masked >> layout.mantissa_bits) & exp_mask;
    const std::uint64_t mant_bits = masked & mant_mask;

    return (exp_bits == 0ULL) && (mant_bits != 0ULL);
}

StatusCode resolve_bit_mask(DType dtype, const BitFlipSpec& spec, DeterministicRng& rng,
                            std::uint64_t& out_mask) noexcept {
    out_mask = 0ULL;
    if (spec.bits_per_element == 0U) {
        return StatusCode::InvalidArgument;
    }

    std::uint8_t bit_lo = 0U;
    std::uint8_t bit_hi = 0U;
    const StatusCode region_rc = resolve_region_bounds(dtype, spec, bit_lo, bit_hi);
    if (region_rc != StatusCode::Ok) {
        return region_rc;
    }

    if (spec.region == BitRegion::ExplicitBit) {
        if (spec.bits_per_element > 1U) {
            return StatusCode::InvalidArgument;
        }
        out_mask = 1ULL << bit_lo;
        return StatusCode::Ok;
    }

    const std::uint8_t span = static_cast<std::uint8_t>(bit_hi - bit_lo);
    const std::uint8_t count = std::min(spec.bits_per_element, span);

    if (count == 1U) {
        const std::uint64_t offset = rng.uniform_index(static_cast<std::uint64_t>(span));
        out_mask = 1ULL << static_cast<std::uint8_t>(bit_lo + offset);
        return StatusCode::Ok;
    }

    std::array<std::uint8_t, 64> pool{};
    for (std::uint8_t i = 0U; i < span; ++i) {
        pool[i] = static_cast<std::uint8_t>(bit_lo + i);
    }

    std::uint64_t mask = 0ULL;
    for (std::uint8_t i = 0U; i < count; ++i) {
        const std::uint64_t remaining = static_cast<std::uint64_t>(span - i);
        const std::uint8_t pick = static_cast<std::uint8_t>(i + rng.uniform_index(remaining));
        std::swap(pool[i], pool[pick]);
        mask |= (1ULL << pool[i]);
    }
    out_mask = mask;
    return StatusCode::Ok;
}

StatusCode flip_element_bits(void* element_ptr, DType dtype, std::uint64_t xor_mask,
                             bool* out_became_nan_or_inf, bool* out_became_subnormal) noexcept {
    if (out_became_nan_or_inf != nullptr) {
        *out_became_nan_or_inf = false;
    }
    if (out_became_subnormal != nullptr) {
        *out_became_subnormal = false;
    }
    if (element_ptr == nullptr) {
        return StatusCode::InvalidArgument;
    }

    const std::size_t nbytes = dtype_size_bytes(dtype);
    if (nbytes == 0U || nbytes > sizeof(std::uint64_t)) {
        return StatusCode::UnsupportedDType;
    }

    const std::uint64_t valid_mask = width_bitmask(static_cast<std::uint8_t>(nbytes * 8U));
    const std::uint64_t applied_xor = xor_mask & valid_mask;
    if (applied_xor == 0ULL) {
        return StatusCode::Ok;
    }

    std::uint64_t raw_bits = 0ULL;
    std::memcpy(&raw_bits, element_ptr, nbytes);
    const std::uint64_t mutated = (raw_bits ^ applied_xor) & valid_mask;
    std::memcpy(element_ptr, &mutated, nbytes);

    if (out_became_nan_or_inf != nullptr) {
        *out_became_nan_or_inf =
            !is_bits_nan_or_inf(raw_bits, dtype) && is_bits_nan_or_inf(mutated, dtype);
    }
    if (out_became_subnormal != nullptr) {
        *out_became_subnormal =
            !is_bits_subnormal(raw_bits, dtype) && is_bits_subnormal(mutated, dtype);
    }
    return StatusCode::Ok;
}

StatusCode inject_bitflip_scalar(void* element_ptr, DType dtype, const BitFlipSpec& spec,
                                 DeterministicRng& rng, FaultReport* out_report) noexcept {
    FaultReport local_report{};
    if (element_ptr == nullptr) {
        local_report.status = StatusCode::InvalidArgument;
        if (out_report != nullptr) {
            *out_report = local_report;
        }
        return StatusCode::InvalidArgument;
    }

    std::uint64_t xor_mask = 0ULL;
    const StatusCode mask_rc = resolve_bit_mask(dtype, spec, rng, xor_mask);
    if (mask_rc != StatusCode::Ok) {
        local_report.status = mask_rc;
        if (out_report != nullptr) {
            *out_report = local_report;
        }
        return mask_rc;
    }

    bool induced_nan_inf = false;
    bool induced_subnormal = false;
    const StatusCode flip_rc =
        flip_element_bits(element_ptr, dtype, xor_mask, &induced_nan_inf, &induced_subnormal);
    local_report.status = flip_rc;
    local_report.total_elements = 1U;
    if (flip_rc == StatusCode::Ok && xor_mask != 0ULL) {
        local_report.elements_mutated = 1U;
        local_report.bits_flipped = static_cast<std::uint64_t>(std::popcount(xor_mask));
        local_report.nan_inf_induced = induced_nan_inf ? 1U : 0U;
        local_report.subnormals_induced = induced_subnormal ? 1U : 0U;
    }
    if (out_report != nullptr) {
        *out_report = local_report;
    }
    return flip_rc;
}

} // namespace kshar::fault
