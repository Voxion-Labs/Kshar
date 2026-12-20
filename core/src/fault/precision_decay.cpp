// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace kshar::fault {

namespace {

[[nodiscard]] double decode_fp_bits_to_f64(std::uint64_t raw_bits, DType dtype) noexcept {
    if (dtype == DType::Float64) {
        return std::bit_cast<double>(raw_bits);
    }
    if (dtype == DType::Float32) {
        const auto bits32 = static_cast<std::uint32_t>(raw_bits & 0xFFFFFFFFULL);
        return static_cast<double>(std::bit_cast<float>(bits32));
    }

    const FloatBitLayout layout = float_bit_layout(dtype);
    const std::uint64_t masked = raw_bits & dtype_bitmask(layout.total_bits);
    const std::uint64_t sign_bit = (masked >> (layout.total_bits - 1U)) & 1ULL;
    const std::uint64_t exp_mask = dtype_bitmask(layout.exponent_bits);
    const std::uint64_t mant_mask = dtype_bitmask(layout.mantissa_bits);
    const std::uint64_t exp_bits = (masked >> layout.mantissa_bits) & exp_mask;
    const std::uint64_t mant_bits = masked & mant_mask;
    const double sign = (sign_bit != 0ULL) ? -1.0 : 1.0;

    if (dtype == DType::Float8E4M3) {
        if (exp_bits == exp_mask && mant_bits == mant_mask) {
            return std::numeric_limits<double>::quiet_NaN();
        }
    } else if (exp_bits == exp_mask) {
        if (mant_bits == 0ULL) {
            return sign * std::numeric_limits<double>::infinity();
        }
        return std::numeric_limits<double>::quiet_NaN();
    }

    if (exp_bits == 0ULL) {
        if (mant_bits == 0ULL) {
            return (sign_bit != 0ULL) ? -0.0 : 0.0;
        }
        const int shift = 1 - layout.exponent_bias - static_cast<int>(layout.mantissa_bits);
        return sign * std::ldexp(static_cast<double>(mant_bits), shift);
    }

    const std::uint64_t full_mant = (1ULL << layout.mantissa_bits) | mant_bits;
    const int shift =
        static_cast<int>(exp_bits) - layout.exponent_bias - static_cast<int>(layout.mantissa_bits);
    return sign * std::ldexp(static_cast<double>(full_mant), shift);
}

[[nodiscard]] std::uint64_t round_positive_fraction(double value, RoundingMode mode,
                                                    DeterministicRng& rng) noexcept {
    const double floored = std::floor(value);
    const double frac = value - floored;
    auto base = static_cast<std::uint64_t>(floored);

    switch (mode) {
    case RoundingMode::TruncateZero:
        return base;
    case RoundingMode::NearestEven:
        if (frac > 0.5 || (frac == 0.5 && (base & 1ULL) != 0ULL)) {
            return base + 1ULL;
        }
        return base;
    case RoundingMode::Stochastic:
        if (frac > 0.0 && rng.next_unit_f64() < frac) {
            return base + 1ULL;
        }
        return base;
    }
    return base;
}

[[nodiscard]] double quantize_to_fp_target(double value, const FloatBitLayout& target,
                                           RoundingMode mode, bool flush_subnormals,
                                           DeterministicRng& rng) noexcept {
    if (std::isnan(value)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const bool negative = std::signbit(value);
    const double sign = negative ? -1.0 : 1.0;
    const double abs_val = std::fabs(value);

    const std::int32_t max_exp_field = static_cast<std::int32_t>((1U << target.exponent_bits) - 1U);
    const std::int32_t max_finite_exp_field = target.has_inf ? (max_exp_field - 1) : max_exp_field;
    const std::uint64_t implicit_bit = 1ULL << target.mantissa_bits;
    const std::uint64_t max_mant_plus_one = 1ULL << (target.mantissa_bits + 1U);
    const std::uint64_t max_finite_mant = target.has_inf
                                              ? ((1ULL << target.mantissa_bits) - 1ULL)
                                              : ((1ULL << target.mantissa_bits) - 2ULL);

    if (std::isinf(abs_val)) {
        if (target.has_inf) {
            return sign * std::numeric_limits<double>::infinity();
        }
        const int shift =
            max_finite_exp_field - target.exponent_bias - static_cast<int>(target.mantissa_bits);
        return sign * std::ldexp(static_cast<double>(implicit_bit | max_finite_mant), shift);
    }

    if (abs_val == 0.0) {
        return negative ? -0.0 : 0.0;
    }

    const int min_normal_exp = 1 - target.exponent_bias;
    const double min_normal_val = std::ldexp(1.0, min_normal_exp);
    if (abs_val < min_normal_val) {
        if (flush_subnormals) {
            return negative ? -0.0 : 0.0;
        }
        const int sub_shift = min_normal_exp - static_cast<int>(target.mantissa_bits);
        const double scaled_sub = std::ldexp(abs_val, -sub_shift);
        const std::uint64_t q_sub = round_positive_fraction(scaled_sub, mode, rng);
        return sign * std::ldexp(static_cast<double>(q_sub), sub_shift);
    }

    int frexp_exp = 0;
    const double norm_frac = std::frexp(abs_val, &frexp_exp);
    std::int32_t biased_exp = (frexp_exp - 1) + target.exponent_bias;
    const double significand = norm_frac * 2.0;
    const double scaled_norm = significand * static_cast<double>(implicit_bit);

    std::uint64_t q_mant = round_positive_fraction(scaled_norm, mode, rng);
    if (q_mant >= max_mant_plus_one) {
        q_mant = implicit_bit;
        ++biased_exp;
    }

    const std::uint64_t max_finite_full_mant = implicit_bit | max_finite_mant;
    if (biased_exp > max_finite_exp_field ||
        (biased_exp == max_finite_exp_field && q_mant > max_finite_full_mant)) {
        if (target.has_inf) {
            return sign * std::numeric_limits<double>::infinity();
        }
        const int shift =
            max_finite_exp_field - target.exponent_bias - static_cast<int>(target.mantissa_bits);
        return sign * std::ldexp(static_cast<double>(max_finite_full_mant), shift);
    }

    const int reconstruct_shift =
        biased_exp - target.exponent_bias - static_cast<int>(target.mantissa_bits);
    return sign * std::ldexp(static_cast<double>(q_mant), reconstruct_shift);
}

[[nodiscard]] std::uint64_t encode_f64_to_fp_bits(double value, DType dtype,
                                                  RoundingMode mode, bool flush_subnormals,
                                                  DeterministicRng& rng) noexcept {
    if (dtype == DType::Float64) {
        return std::bit_cast<std::uint64_t>(value);
    }
    if (dtype == DType::Float32) {
        const auto f32 = static_cast<float>(value);
        return static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(f32));
    }

    const FloatBitLayout layout = float_bit_layout(dtype);
    const std::uint64_t sign_bit = std::signbit(value) ? (1ULL << (layout.total_bits - 1U)) : 0ULL;
    const std::uint64_t exp_mask = dtype_bitmask(layout.exponent_bits);
    const std::uint64_t mant_mask = dtype_bitmask(layout.mantissa_bits);

    if (std::isnan(value)) {
        if (dtype == DType::Float8E4M3 || layout.mantissa_bits == 0U) {
            return sign_bit | (exp_mask << layout.mantissa_bits) | mant_mask;
        }
        const std::uint64_t qnan_bit = 1ULL << (layout.mantissa_bits - 1U);
        return sign_bit | (exp_mask << layout.mantissa_bits) | qnan_bit;
    }

    const double quantized = quantize_to_fp_target(value, layout, mode, flush_subnormals, rng);
    const double abs_q = std::fabs(quantized);

    if (std::isinf(abs_q)) {
        return sign_bit | (exp_mask << layout.mantissa_bits);
    }
    if (abs_q == 0.0) {
        return sign_bit;
    }

    const int min_normal_exp = 1 - layout.exponent_bias;
    const double min_normal_val = std::ldexp(1.0, min_normal_exp);
    if (abs_q < min_normal_val) {
        const int sub_shift = min_normal_exp - static_cast<int>(layout.mantissa_bits);
        const auto sub_mant =
            static_cast<std::uint64_t>(std::llround(std::ldexp(abs_q, -sub_shift)));
        return sign_bit | (sub_mant & mant_mask);
    }

    int frexp_exp = 0;
    const double norm_frac = std::frexp(abs_q, &frexp_exp);
    const auto biased_exp =
        static_cast<std::uint64_t>((frexp_exp - 1) + layout.exponent_bias) & exp_mask;
    const double frac_part = (norm_frac * 2.0) - 1.0;
    const auto mant_bits = static_cast<std::uint64_t>(std::llround(
                               std::ldexp(frac_part, static_cast<int>(layout.mantissa_bits)))) &
                           mant_mask;
    return sign_bit | (biased_exp << layout.mantissa_bits) | mant_bits;
}

[[nodiscard]] double compute_tensor_absmax(const TensorView& view, std::uint64_t total_elems) noexcept {
    double max_abs = 0.0;
    const std::size_t nbytes = dtype_size_bytes(view.dtype);
    for (std::uint64_t idx = 0U; idx < total_elems; ++idx) {
        const void* ptr = tensor_element_ptr(view, idx);
        std::uint64_t raw = 0ULL;
        std::memcpy(&raw, ptr, nbytes);
        const double val = decode_fp_bits_to_f64(raw, view.dtype);
        if (std::isfinite(val)) {
            max_abs = std::max(max_abs, std::fabs(val));
        }
    }
    return max_abs;
}

[[nodiscard]] double quantize_to_int8_symmetric(double value, double scale, RoundingMode mode,
                                                DeterministicRng& rng) noexcept {
    if (!std::isfinite(value) || scale <= 0.0) {
        return value;
    }
    const bool negative = std::signbit(value);
    const double abs_scaled = std::fabs(value) / scale;
    const std::uint64_t rounded = round_positive_fraction(abs_scaled, mode, rng);
    const std::uint64_t clamped = std::min<std::uint64_t>(rounded, 127ULL);
    const double signed_q = negative ? -static_cast<double>(clamped) : static_cast<double>(clamped);
    return signed_q * scale;
}

} // namespace

StatusCode apply_precision_decay(const TensorView& view, const PrecisionDecaySpec& spec,
                                 DeterministicRng& rng, FaultReport& out_report) {
    out_report = FaultReport{};

    std::uint64_t total_elems = 0U;
    const StatusCode view_rc = validate_writable_tensor(view, total_elems);
    if (view_rc != StatusCode::Ok) {
        out_report.status = view_rc;
        return view_rc;
    }

    if (!dtype_is_floating(view.dtype)) {
        out_report.status = StatusCode::UnsupportedDType;
        return StatusCode::UnsupportedDType;
    }

    const bool supported_target =
        dtype_is_floating(spec.simulated_dtype) || (spec.simulated_dtype == DType::Int8);
    if (!supported_target) {
        out_report.status = StatusCode::UnsupportedDType;
        return StatusCode::UnsupportedDType;
    }

    if (!std::isfinite(spec.drift_scale) || spec.drift_scale < 0.0) {
        out_report.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    out_report.total_elements = total_elems;
    if (total_elems == 0U) {
        return StatusCode::Ok;
    }

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::size_t nbytes = dtype_size_bytes(view.dtype);
    const FloatBitLayout target_layout = float_bit_layout(spec.simulated_dtype);

    double int8_scale = 0.0;
    if (spec.simulated_dtype == DType::Int8) {
        const double absmax = compute_tensor_absmax(view, total_elems);
        if (absmax > 0.0) {
            int8_scale = absmax / 127.0;
        }
    }

    for (std::uint64_t idx = 0U; idx < total_elems; ++idx) {
        void* elem_ptr = tensor_element_ptr(view, idx);
        std::uint64_t raw_bits = 0ULL;
        std::memcpy(&raw_bits, elem_ptr, nbytes);

        const double orig_val = decode_fp_bits_to_f64(raw_bits, view.dtype);
        double quantized_val = orig_val;
        if (spec.simulated_dtype == DType::Int8) {
            quantized_val = quantize_to_int8_symmetric(orig_val, int8_scale, spec.rounding, rng);
        } else {
            quantized_val = quantize_to_fp_target(orig_val, target_layout, spec.rounding,
                                                  spec.flush_subnormals_to_zero, rng);
        }

        double decayed_val = quantized_val;
        if (std::isfinite(orig_val) && std::isfinite(quantized_val) && spec.drift_scale != 1.0) {
            decayed_val = orig_val + ((quantized_val - orig_val) * spec.drift_scale);
        }

        const std::uint64_t new_bits = encode_f64_to_fp_bits(
            decayed_val, view.dtype, RoundingMode::NearestEven, spec.flush_subnormals_to_zero, rng);
        const std::uint64_t delta = raw_bits ^ new_bits;
        if (delta == 0ULL) {
            continue;
        }

        std::memcpy(elem_ptr, &new_bits, nbytes);
        ++out_report.elements_mutated;
        out_report.bits_flipped += static_cast<std::uint64_t>(std::popcount(delta));
        if (!is_bits_nan_or_inf(raw_bits, view.dtype) &&
            is_bits_nan_or_inf(new_bits, view.dtype)) {
            ++out_report.nan_inf_induced;
        }
        if (!is_bits_subnormal(raw_bits, view.dtype) &&
            is_bits_subnormal(new_bits, view.dtype)) {
            ++out_report.subnormals_induced;
        }
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    out_report.elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_report.status = StatusCode::Ok;
    return StatusCode::Ok;
}

} // namespace kshar::fault
