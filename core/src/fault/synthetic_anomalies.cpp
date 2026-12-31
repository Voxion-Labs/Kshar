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
#include <vector>

namespace kshar::fault {

namespace {

[[nodiscard]] std::uint64_t make_nan_or_inf_pattern(DType dtype, bool quiet_nan,
                                                    bool negative) noexcept {
    const FloatBitLayout layout = float_bit_layout(dtype);
    const std::uint64_t sign_bit = negative ? (1ULL << (layout.total_bits - 1U)) : 0ULL;
    const std::uint64_t exp_mask = dtype_bitmask(layout.exponent_bits);
    const std::uint64_t mant_mask = dtype_bitmask(layout.mantissa_bits);

    if (dtype == DType::Float8E4M3 || layout.mantissa_bits == 0U) {
        return sign_bit | (exp_mask << layout.mantissa_bits) | mant_mask;
    }

    if (quiet_nan) {
        const std::uint64_t qbit = 1ULL << (layout.mantissa_bits - 1U);
        return sign_bit | (exp_mask << layout.mantissa_bits) | qbit;
    }
    return sign_bit | (exp_mask << layout.mantissa_bits) | 1ULL;
}

[[nodiscard]] std::uint64_t make_subnormal_pattern(DType dtype, std::uint64_t raw_bits,
                                                   double intensity,
                                                   DeterministicRng& rng) noexcept {
    const FloatBitLayout layout = float_bit_layout(dtype);
    const std::uint64_t sign_mask = 1ULL << (layout.total_bits - 1U);
    const std::uint64_t mant_mask = dtype_bitmask(layout.mantissa_bits);
    const std::uint64_t preserve_sign = raw_bits & sign_mask;

    const std::uint64_t max_mant = mant_mask;
    std::uint64_t mant = 1ULL;
    if (max_mant > 1ULL) {
        const std::uint64_t scaled =
            static_cast<std::uint64_t>(std::min(1.0, intensity) * static_cast<double>(max_mant));
        const std::uint64_t bound = std::max<std::uint64_t>(1ULL, scaled);
        mant = 1ULL + rng.uniform_index(bound);
        if (mant > max_mant) {
            mant = max_mant;
        }
    }
    return preserve_sign | (mant & mant_mask);
}

void write_element_with_stats(void* elem_ptr, DType dtype, std::size_t nbytes,
                              std::uint64_t old_bits, std::uint64_t new_bits,
                              FaultReport& report) noexcept {
    const std::uint64_t delta = old_bits ^ new_bits;
    if (delta == 0ULL) {
        return;
    }
    std::memcpy(elem_ptr, &new_bits, nbytes);
    ++report.elements_mutated;
    report.bits_flipped += static_cast<std::uint64_t>(std::popcount(delta));
    if (!is_bits_nan_or_inf(old_bits, dtype) && is_bits_nan_or_inf(new_bits, dtype)) {
        ++report.nan_inf_induced;
    }
    if (!is_bits_subnormal(old_bits, dtype) && is_bits_subnormal(new_bits, dtype)) {
        ++report.subnormals_induced;
    }
}

[[nodiscard]] StatusCode run_nan_cascade(const TensorView& view, std::uint64_t total_elems,
                                         const SyntheticAnomalySpec& spec, DeterministicRng& rng,
                                         FaultReport& out_report) {
    if (!dtype_is_floating(view.dtype)) {
        return StatusCode::UnsupportedDType;
    }
    if (spec.target_count == 0U) {
        return StatusCode::Ok;
    }

    const std::uint64_t tile = std::max<std::uint64_t>(1ULL, spec.tile_size);
    const std::size_t seed_count =
        static_cast<std::size_t>(std::min<std::uint64_t>(spec.target_count, total_elems));
    std::vector<std::uint64_t> anchors;
    const StatusCode sample_rc = rng.sample_unique_indices(total_elems, seed_count, anchors);
    if (sample_rc != StatusCode::Ok) {
        return sample_rc;
    }

    const std::size_t nbytes = dtype_size_bytes(view.dtype);
    for (const std::uint64_t anchor : anchors) {
        const std::uint64_t span = std::min<std::uint64_t>(tile, total_elems);
        for (std::uint64_t step = 0U; step < span; ++step) {
            if (out_report.elements_mutated >= spec.target_count && tile == 1ULL) {
                break;
            }
            const std::uint64_t idx = (anchor + step) % total_elems;
            void* elem_ptr = tensor_element_ptr(view, idx);
            std::uint64_t raw_bits = 0ULL;
            std::memcpy(&raw_bits, elem_ptr, nbytes);
            if (is_bits_nan_or_inf(raw_bits, view.dtype)) {
                continue;
            }
            const bool neg = rng.bernoulli(0.5);
            const std::uint64_t poison = make_nan_or_inf_pattern(view.dtype, spec.quiet_nan, neg);
            write_element_with_stats(elem_ptr, view.dtype, nbytes, raw_bits, poison, out_report);
        }
    }
    return StatusCode::Ok;
}

[[nodiscard]] StatusCode run_subnormal_storm(const TensorView& view, std::uint64_t total_elems,
                                             const SyntheticAnomalySpec& spec,
                                             DeterministicRng& rng, FaultReport& out_report) {
    if (!dtype_is_floating(view.dtype)) {
        return StatusCode::UnsupportedDType;
    }
    if (spec.target_count == 0U) {
        return StatusCode::Ok;
    }

    const std::size_t target =
        static_cast<std::size_t>(std::min<std::uint64_t>(spec.target_count, total_elems));
    std::vector<std::uint64_t> indices;
    const StatusCode sample_rc = rng.sample_unique_indices(total_elems, target, indices);
    if (sample_rc != StatusCode::Ok) {
        return sample_rc;
    }
    std::sort(indices.begin(), indices.end());

    const std::size_t nbytes = dtype_size_bytes(view.dtype);
    for (const std::uint64_t idx : indices) {
        void* elem_ptr = tensor_element_ptr(view, idx);
        std::uint64_t raw_bits = 0ULL;
        std::memcpy(&raw_bits, elem_ptr, nbytes);
        const std::uint64_t sub_bits =
            make_subnormal_pattern(view.dtype, raw_bits, spec.intensity, rng);
        write_element_with_stats(elem_ptr, view.dtype, nbytes, raw_bits, sub_bits, out_report);
    }
    return StatusCode::Ok;
}

[[nodiscard]] StatusCode run_silent_bit_rot(const TensorView& view, std::uint64_t total_elems,
                                            const SyntheticAnomalySpec& spec, DeterministicRng& rng,
                                            FaultReport& out_report) {
    if (spec.target_count == 0U && spec.intensity <= 0.0) {
        return StatusCode::Ok;
    }

    BitFlipSpec rot_spec{};
    rot_spec.region = dtype_is_floating(view.dtype) ? BitRegion::Mantissa : BitRegion::Any;
    rot_spec.bits_per_element = (spec.intensity > 1.0) ? 2U : 1U;
    rot_spec.target_count = spec.target_count;
    if (spec.target_count == 0U) {
        rot_spec.injection_rate = std::min(1.0, spec.intensity);
    }

    if (rot_spec.target_count > 0U) {
        const std::size_t target =
            static_cast<std::size_t>(std::min<std::uint64_t>(rot_spec.target_count, total_elems));
        std::vector<std::uint64_t> indices;
        const StatusCode sample_rc = rng.sample_unique_indices(total_elems, target, indices);
        if (sample_rc != StatusCode::Ok) {
            return sample_rc;
        }
        std::sort(indices.begin(), indices.end());
        for (const std::uint64_t idx : indices) {
            FaultReport elem_rep{};
            const StatusCode rc = inject_bitflip_scalar(tensor_element_ptr(view, idx), view.dtype,
                                                        rot_spec, rng, &elem_rep);
            if (rc != StatusCode::Ok) {
                return rc;
            }
            out_report.elements_mutated += elem_rep.elements_mutated;
            out_report.bits_flipped += elem_rep.bits_flipped;
            out_report.nan_inf_induced += elem_rep.nan_inf_induced;
            out_report.subnormals_induced += elem_rep.subnormals_induced;
        }
        return StatusCode::Ok;
    }

    return inject_tensor_bitflips(view, rot_spec, rng, out_report);
}

[[nodiscard]] StatusCode run_reduction_scramble(const TensorView& view, std::uint64_t total_elems,
                                                const SyntheticAnomalySpec& spec,
                                                DeterministicRng& rng, FaultReport& out_report) {
    const std::uint64_t tile = std::max<std::uint64_t>(2ULL, spec.tile_size);
    const std::uint64_t num_tiles = (total_elems + tile - 1ULL) / tile;
    const std::uint64_t max_tiles =
        (spec.target_count == 0U) ? num_tiles : std::min<std::uint64_t>(spec.target_count, num_tiles);
    const std::size_t nbytes = dtype_size_bytes(view.dtype);

    std::vector<std::uint64_t> tile_order;
    const StatusCode sample_rc = rng.sample_unique_indices(
        num_tiles, static_cast<std::size_t>(max_tiles), tile_order);
    if (sample_rc != StatusCode::Ok) {
        return sample_rc;
    }

    for (const std::uint64_t tile_idx : tile_order) {
        const std::uint64_t begin = tile_idx * tile;
        const std::uint64_t end = std::min<std::uint64_t>(begin + tile, total_elems);
        const std::uint64_t len = end - begin;
        if (len < 2U) {
            continue;
        }

        // Fisher-Yates multiset shuffle within the tile preserves element values while scrambling
        // floating-point reduction associativity order.
        for (std::uint64_t i = len - 1U; i > 0U; --i) {
            const std::uint64_t j = rng.uniform_index(i + 1U);
            if (i == j) {
                continue;
            }
            void* ptr_i = tensor_element_ptr(view, begin + i);
            void* ptr_j = tensor_element_ptr(view, begin + j);
            std::uint64_t bits_i = 0ULL;
            std::uint64_t bits_j = 0ULL;
            std::memcpy(&bits_i, ptr_i, nbytes);
            std::memcpy(&bits_j, ptr_j, nbytes);
            if (bits_i != bits_j) {
                std::memcpy(ptr_i, &bits_j, nbytes);
                std::memcpy(ptr_j, &bits_i, nbytes);
                const std::uint64_t diff_bits =
                    static_cast<std::uint64_t>(std::popcount(bits_i ^ bits_j));
                out_report.elements_mutated += 2U;
                out_report.bits_flipped += diff_bits * 2U;
            }
        }
    }

    if (spec.intensity > 0.0 && dtype_is_floating(view.dtype)) {
        const FloatBitLayout layout = float_bit_layout(view.dtype);
        if (layout.mantissa_bits > 0U) {
            const std::uint64_t lsb_flip_count = std::min<std::uint64_t>(
                total_elems, std::max<std::uint64_t>(1ULL, spec.target_count));
            std::vector<std::uint64_t> ulp_sites;
            const StatusCode ulp_rc = rng.sample_unique_indices(
                total_elems, static_cast<std::size_t>(lsb_flip_count), ulp_sites);
            if (ulp_rc != StatusCode::Ok) {
                return ulp_rc;
            }
            for (const std::uint64_t site : ulp_sites) {
                void* elem_ptr = tensor_element_ptr(view, site);
                std::uint64_t raw_bits = 0ULL;
                std::memcpy(&raw_bits, elem_ptr, nbytes);
                if (!is_bits_nan_or_inf(raw_bits, view.dtype)) {
                    const std::uint64_t new_bits = raw_bits ^ 1ULL;
                    write_element_with_stats(elem_ptr, view.dtype, nbytes, raw_bits, new_bits,
                                             out_report);
                }
            }
        }
    }

    return StatusCode::Ok;
}

} // namespace

StatusCode apply_synthetic_anomaly(const TensorView& view, const SyntheticAnomalySpec& spec,
                                   DeterministicRng& rng, FaultReport& out_report) {
    out_report = FaultReport{};

    std::uint64_t total_elems = 0U;
    const StatusCode view_rc = validate_writable_tensor(view, total_elems);
    if (view_rc != StatusCode::Ok) {
        out_report.status = view_rc;
        return view_rc;
    }

    if (!std::isfinite(spec.intensity) || spec.intensity < 0.0) {
        out_report.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    out_report.total_elements = total_elems;
    if (total_elems == 0U) {
        return StatusCode::Ok;
    }

    const std::uint64_t start_ns = hal::monotonic_ns();
    StatusCode op_rc = StatusCode::InvalidArgument;

    switch (spec.kind) {
    case FaultKind::NanCascade:
        op_rc = run_nan_cascade(view, total_elems, spec, rng, out_report);
        break;
    case FaultKind::SubnormalStorm:
        op_rc = run_subnormal_storm(view, total_elems, spec, rng, out_report);
        break;
    case FaultKind::BitRot:
        op_rc = run_silent_bit_rot(view, total_elems, spec, rng, out_report);
        break;
    case FaultKind::ReductionScramble:
        op_rc = run_reduction_scramble(view, total_elems, spec, rng, out_report);
        break;
    case FaultKind::BitFlip:
    case FaultKind::StuckAtZero:
    case FaultKind::StuckAtOne:
    case FaultKind::Burst:
    case FaultKind::PrecisionDecay:
        op_rc = StatusCode::InvalidArgument;
        break;
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    out_report.elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_report.total_elements = total_elems;
    out_report.status = op_rc;
    return op_rc;
}

StatusCode execute_fault_campaign(const TensorView& view, const FaultCampaignSpec& spec,
                                  DeterministicRng& rng, FaultReport& out_report) {
    switch (spec.kind) {
    case FaultKind::BitFlip:
        return inject_tensor_bitflips(view, spec.bit_flip, rng, out_report);
    case FaultKind::StuckAtZero: {
        StuckBitSpec stuck = spec.stuck_bit;
        stuck.stuck_to_one = false;
        return apply_stuck_bit_faults(view, stuck, rng, out_report);
    }
    case FaultKind::StuckAtOne: {
        StuckBitSpec stuck = spec.stuck_bit;
        stuck.stuck_to_one = true;
        return apply_stuck_bit_faults(view, stuck, rng, out_report);
    }
    case FaultKind::Burst:
        return apply_burst_faults(view, spec.burst, rng, out_report);
    case FaultKind::PrecisionDecay:
        return apply_precision_decay(view, spec.decay, rng, out_report);
    case FaultKind::NanCascade:
    case FaultKind::SubnormalStorm:
    case FaultKind::BitRot:
    case FaultKind::ReductionScramble: {
        SyntheticAnomalySpec anomaly = spec.anomaly;
        anomaly.kind = spec.kind;
        return apply_synthetic_anomaly(view, anomaly, rng, out_report);
    }
    }

    out_report = FaultReport{};
    out_report.status = StatusCode::InvalidArgument;
    return StatusCode::InvalidArgument;
}

} // namespace kshar::fault
