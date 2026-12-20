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
#include <unordered_set>
#include <vector>

namespace kshar::fault {

namespace {

[[nodiscard]] StatusCode sample_clustered_indices(std::uint64_t total_elems, std::size_t count,
                                                  double clustering, DeterministicRng& rng,
                                                  std::vector<std::uint64_t>& out) {
    out.clear();
    if (count == 0U) {
        return StatusCode::Ok;
    }
    if (clustering <= 0.0 || count * 2ULL >= total_elems) {
        return rng.sample_unique_indices(total_elems, count, out);
    }

    out.reserve(count);
    std::unordered_set<std::uint64_t> seen;
    seen.reserve(count * 2U);

    std::uint64_t cursor = rng.uniform_index(total_elems);
    while (out.size() < count) {
        if (seen.insert(cursor).second) {
            out.push_back(cursor);
            if (out.size() >= count) {
                break;
            }
        }

        if (rng.bernoulli(clustering)) {
            cursor = (cursor + 1U) % total_elems;
        } else {
            cursor = rng.uniform_index(total_elems);
        }
    }
    std::sort(out.begin(), out.end());
    return StatusCode::Ok;
}

} // namespace

StatusCode apply_stuck_bit_faults(const TensorView& view, const StuckBitSpec& spec,
                                  DeterministicRng& rng, FaultReport& out_report) {
    out_report = FaultReport{};

    std::uint64_t total_elems = 0U;
    const StatusCode view_rc = validate_writable_tensor(view, total_elems);
    if (view_rc != StatusCode::Ok) {
        out_report.status = view_rc;
        return view_rc;
    }

    if (!std::isfinite(spec.spatial_clustering) || spec.spatial_clustering < 0.0 ||
        spec.spatial_clustering > 1.0) {
        out_report.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    BitFlipSpec bit_spec{};
    bit_spec.region = spec.region;
    bit_spec.explicit_bit_index = spec.explicit_bit_index;
    bit_spec.bits_per_element = 1U;

    std::uint64_t probe_mask = 0ULL;
    DeterministicRng probe_rng(0ULL);
    const StatusCode spec_rc = resolve_bit_mask(view.dtype, bit_spec, probe_rng, probe_mask);
    if (spec_rc != StatusCode::Ok) {
        out_report.status = spec_rc;
        return spec_rc;
    }

    out_report.total_elements = total_elems;
    if (total_elems == 0U || spec.cell_count == 0U) {
        return StatusCode::Ok;
    }

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::size_t target_sites =
        static_cast<std::size_t>(std::min<std::uint64_t>(spec.cell_count, total_elems));

    std::vector<std::uint64_t> sites;
    const StatusCode sample_rc = sample_clustered_indices(total_elems, target_sites,
                                                          spec.spatial_clustering, rng, sites);
    if (sample_rc != StatusCode::Ok) {
        out_report.status = sample_rc;
        return sample_rc;
    }

    const std::size_t nbytes = dtype_size_bytes(view.dtype);
    const std::uint64_t valid_mask = dtype_bitmask(static_cast<std::uint8_t>(nbytes * 8U));
    StatusCode op_rc = StatusCode::Ok;

    for (const std::uint64_t linear_idx : sites) {
        std::uint64_t bit_mask = 0ULL;
        op_rc = resolve_bit_mask(view.dtype, bit_spec, rng, bit_mask);
        if (op_rc != StatusCode::Ok) {
            break;
        }
        bit_mask &= valid_mask;

        void* elem_ptr = tensor_element_ptr(view, linear_idx);
        std::uint64_t raw_bits = 0ULL;
        std::memcpy(&raw_bits, elem_ptr, nbytes);

        const std::uint64_t mutated =
            spec.stuck_to_one ? ((raw_bits | bit_mask) & valid_mask)
                              : (raw_bits & (~bit_mask & valid_mask));
        const std::uint64_t delta = raw_bits ^ mutated;
        if (delta == 0ULL) {
            continue;
        }

        std::memcpy(elem_ptr, &mutated, nbytes);
        ++out_report.elements_mutated;
        out_report.bits_flipped += static_cast<std::uint64_t>(std::popcount(delta));
        if (!is_bits_nan_or_inf(raw_bits, view.dtype) && is_bits_nan_or_inf(mutated, view.dtype)) {
            ++out_report.nan_inf_induced;
        }
        if (!is_bits_subnormal(raw_bits, view.dtype) && is_bits_subnormal(mutated, view.dtype)) {
            ++out_report.subnormals_induced;
        }
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    out_report.elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_report.status = op_rc;
    return op_rc;
}

} // namespace kshar::fault
