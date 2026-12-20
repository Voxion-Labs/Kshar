// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace kshar::fault {

namespace {

[[nodiscard]] std::uint64_t generate_burst_xor_mask(std::uint8_t dtype_bits,
                                                    std::uint32_t requested_width,
                                                    bool random_mask,
                                                    DeterministicRng& rng) noexcept {
    const std::uint8_t eff_width =
        static_cast<std::uint8_t>(std::min<std::uint32_t>(requested_width, dtype_bits));
    const std::uint8_t max_shift = static_cast<std::uint8_t>(dtype_bits - eff_width);
    const std::uint8_t start_bit =
        static_cast<std::uint8_t>(rng.uniform_index(static_cast<std::uint64_t>(max_shift) + 1U));
    const std::uint64_t window_mask = dtype_bitmask(eff_width) << start_bit;

    if (!random_mask) {
        return window_mask;
    }

    std::uint64_t random_bits = rng.next_u64() & window_mask;
    if (random_bits == 0ULL) {
        random_bits = 1ULL << start_bit;
    }
    return random_bits;
}

} // namespace

StatusCode apply_burst_faults(const TensorView& view, const BurstFaultSpec& spec,
                              DeterministicRng& rng, FaultReport& out_report) {
    out_report = FaultReport{};

    std::uint64_t total_elems = 0U;
    const StatusCode view_rc = validate_writable_tensor(view, total_elems);
    if (view_rc != StatusCode::Ok) {
        out_report.status = view_rc;
        return view_rc;
    }

    if (spec.burst_bit_width == 0U || spec.adjacent_elements == 0U) {
        out_report.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    out_report.total_elements = total_elems;
    if (total_elems == 0U || spec.burst_count == 0U) {
        return StatusCode::Ok;
    }

    const std::uint8_t dtype_bits = static_cast<std::uint8_t>(dtype_size_bytes(view.dtype) * 8U);
    if (dtype_bits == 0U) {
        out_report.status = StatusCode::UnsupportedDType;
        return StatusCode::UnsupportedDType;
    }

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::uint64_t eff_adj =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(spec.adjacent_elements), total_elems);

    StatusCode op_rc = StatusCode::Ok;
    for (std::uint64_t burst_idx = 0U; burst_idx < spec.burst_count; ++burst_idx) {
        const std::uint64_t anchor = rng.uniform_index(total_elems);
        const std::uint64_t xor_mask = generate_burst_xor_mask(
            dtype_bits, spec.burst_bit_width, spec.random_burst_mask, rng);
        const std::uint64_t flip_count = static_cast<std::uint64_t>(std::popcount(xor_mask));

        for (std::uint64_t step = 0U; step < eff_adj; ++step) {
            const std::uint64_t target_idx = (anchor + step) % total_elems;
            void* elem_ptr = tensor_element_ptr(view, target_idx);
            bool became_nan_inf = false;
            bool became_subnormal = false;
            op_rc = flip_element_bits(elem_ptr, view.dtype, xor_mask, &became_nan_inf,
                                      &became_subnormal);
            if (op_rc != StatusCode::Ok) {
                break;
            }
            ++out_report.elements_mutated;
            out_report.bits_flipped += flip_count;
            if (became_nan_inf) {
                ++out_report.nan_inf_induced;
            }
            if (became_subnormal) {
                ++out_report.subnormals_induced;
            }
        }
        if (op_rc != StatusCode::Ok) {
            break;
        }
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    out_report.elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_report.status = op_rc;
    return op_rc;
}

} // namespace kshar::fault
