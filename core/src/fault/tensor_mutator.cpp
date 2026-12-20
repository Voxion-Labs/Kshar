// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/hal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace kshar::fault {

namespace {

StatusCode validate_writable_view(const TensorView& view, std::uint64_t& out_numel) noexcept {
    out_numel = 0U;
    if (!view.is_valid()) {
        return StatusCode::InvalidArgument;
    }
    if (!view.writable) {
        return StatusCode::ReadOnlyBuffer;
    }

    const std::int64_t signed_numel = view.numel();
    if (signed_numel < 0) {
        return StatusCode::InvalidStride;
    }

    const std::size_t ndim = static_cast<std::size_t>(view.ndim);
    for (std::size_t d = 0U; d < ndim; ++d) {
        if (view.shape[d] > 1 && view.byte_strides[d] != 0) {
            const std::int64_t stride_abs =
                (view.byte_strides[d] < 0) ? -view.byte_strides[d] : view.byte_strides[d];
            if (stride_abs > std::numeric_limits<std::ptrdiff_t>::max() / (view.shape[d] - 1)) {
                return StatusCode::InvalidStride;
            }
        }
    }

    out_numel = static_cast<std::uint64_t>(signed_numel);
    return StatusCode::Ok;
}

[[nodiscard]] void* linear_index_to_ptr(const TensorView& view, std::uint64_t linear_index,
                                        std::size_t elem_bytes, bool is_contiguous) noexcept {
    auto* base = static_cast<std::byte*>(view.data);
    if (view.ndim == 0U) {
        return base;
    }
    if (is_contiguous) {
        const std::ptrdiff_t offset = static_cast<std::ptrdiff_t>(linear_index * elem_bytes);
        return base + offset;
    }

    std::uint64_t rem = linear_index;
    std::ptrdiff_t byte_offset = 0;
    for (std::size_t idx = static_cast<std::size_t>(view.ndim); idx > 0U; --idx) {
        const std::size_t dim = idx - 1U;
        const std::uint64_t dim_len = static_cast<std::uint64_t>(view.shape[dim]);
        const std::uint64_t coord = (dim_len > 0U) ? (rem % dim_len) : 0U;
        rem = (dim_len > 0U) ? (rem / dim_len) : 0U;
        byte_offset += static_cast<std::ptrdiff_t>(coord) *
                       static_cast<std::ptrdiff_t>(view.byte_strides[dim]);
    }
    return base + byte_offset;
}

StatusCode apply_bitflip_at_elem(void* element_ptr, std::uint64_t linear_index, DType dtype,
                                 DeterministicRng& rng, const void* spec_ctx,
                                 FaultReport& report) noexcept {
    static_cast<void>(linear_index);
    const auto* spec = static_cast<const BitFlipSpec*>(spec_ctx);
    if (!rng.bernoulli(spec->injection_rate)) {
        return StatusCode::Ok;
    }

    FaultReport elem_report{};
    const StatusCode rc = inject_bitflip_scalar(element_ptr, dtype, *spec, rng, &elem_report);
    if (rc != StatusCode::Ok) {
        return rc;
    }
    report.elements_mutated += elem_report.elements_mutated;
    report.bits_flipped += elem_report.bits_flipped;
    report.nan_inf_induced += elem_report.nan_inf_induced;
    report.subnormals_induced += elem_report.subnormals_induced;
    return StatusCode::Ok;
}

[[nodiscard]] bool valid_injection_rate(double rate) noexcept {
    return std::isfinite(rate) && rate >= 0.0 && rate <= 1.0;
}

} // namespace

StatusCode validate_writable_tensor(const TensorView& view, std::uint64_t& out_numel) noexcept {
    return validate_writable_view(view, out_numel);
}

void* tensor_element_ptr(const TensorView& view, std::uint64_t linear_index) noexcept {
    const std::size_t elem_bytes = dtype_size_bytes(view.dtype);
    return linear_index_to_ptr(view, linear_index, elem_bytes, view.is_c_contiguous());
}

StatusCode mutate_strided_tensor(const TensorView& view, ElementTransformFn fn,
                                 const void* spec_ctx, DeterministicRng& rng,
                                 FaultReport& out_report) {
    out_report = FaultReport{};
    if (fn == nullptr) {
        out_report.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    std::uint64_t total_elems = 0U;
    const StatusCode view_rc = validate_writable_view(view, total_elems);
    if (view_rc != StatusCode::Ok) {
        out_report.status = view_rc;
        return view_rc;
    }

    out_report.total_elements = total_elems;
    if (total_elems == 0U) {
        return StatusCode::Ok;
    }

    const std::uint64_t start_ns = hal::monotonic_ns();
    StatusCode loop_rc = StatusCode::Ok;

    if (view.ndim == 0U) {
        loop_rc = fn(view.data, 0U, view.dtype, rng, spec_ctx, out_report);
    } else if (view.is_c_contiguous()) {
        const std::size_t elem_bytes = dtype_size_bytes(view.dtype);
        auto* cursor = static_cast<std::byte*>(view.data);
        for (std::uint64_t idx = 0U; idx < total_elems; ++idx) {
            loop_rc = fn(cursor, idx, view.dtype, rng, spec_ctx, out_report);
            if (loop_rc != StatusCode::Ok) {
                break;
            }
            cursor += elem_bytes;
        }
    } else {
        const std::size_t ndim = static_cast<std::size_t>(view.ndim);
        std::array<std::int64_t, kMaxTensorDims> coords{};
        auto* cursor = static_cast<std::byte*>(view.data);

        for (std::uint64_t idx = 0U; idx < total_elems; ++idx) {
            loop_rc = fn(cursor, idx, view.dtype, rng, spec_ctx, out_report);
            if (loop_rc != StatusCode::Ok) {
                break;
            }

            if (idx + 1U >= total_elems) {
                break;
            }

            for (std::size_t step = ndim; step > 0U; --step) {
                const std::size_t dim = step - 1U;
                ++coords[dim];
                if (coords[dim] < view.shape[dim]) {
                    cursor += static_cast<std::ptrdiff_t>(view.byte_strides[dim]);
                    break;
                }
                coords[dim] = 0;
                const auto span_count = static_cast<std::ptrdiff_t>(view.shape[dim] - 1);
                const auto step_bytes = static_cast<std::ptrdiff_t>(view.byte_strides[dim]);
                cursor -= (span_count * step_bytes);
            }
        }
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    out_report.elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_report.status = loop_rc;
    return loop_rc;
}

StatusCode inject_tensor_bitflips(const TensorView& view, const BitFlipSpec& spec,
                                  DeterministicRng& rng, FaultReport& out_report) {
    out_report = FaultReport{};

    std::uint64_t total_elems = 0U;
    const StatusCode view_rc = validate_writable_view(view, total_elems);
    if (view_rc != StatusCode::Ok) {
        out_report.status = view_rc;
        return view_rc;
    }

    if (spec.target_count == 0U && !valid_injection_rate(spec.injection_rate)) {
        out_report.status = StatusCode::InvalidArgument;
        return StatusCode::InvalidArgument;
    }

    std::uint64_t probe_mask = 0ULL;
    DeterministicRng probe_rng(0ULL);
    const StatusCode spec_rc = resolve_bit_mask(view.dtype, spec, probe_rng, probe_mask);
    if (spec_rc != StatusCode::Ok) {
        out_report.status = spec_rc;
        return spec_rc;
    }

    out_report.total_elements = total_elems;
    if (total_elems == 0U) {
        return StatusCode::Ok;
    }

    if (spec.target_count == 0U) {
        if (spec.injection_rate <= 0.0) {
            return StatusCode::Ok;
        }
        return mutate_strided_tensor(view, &apply_bitflip_at_elem, &spec, rng, out_report);
    }

    const std::uint64_t start_ns = hal::monotonic_ns();
    const std::size_t sample_count =
        static_cast<std::size_t>(std::min<std::uint64_t>(spec.target_count, total_elems));
    std::vector<std::uint64_t> indices;
    const StatusCode sample_rc = rng.sample_unique_indices(total_elems, sample_count, indices);
    if (sample_rc != StatusCode::Ok) {
        out_report.status = sample_rc;
        return sample_rc;
    }
    std::sort(indices.begin(), indices.end());

    const std::size_t elem_bytes = dtype_size_bytes(view.dtype);
    const bool is_contig = view.is_c_contiguous();
    StatusCode inject_rc = StatusCode::Ok;

    for (const std::uint64_t linear_idx : indices) {
        void* elem_ptr = linear_index_to_ptr(view, linear_idx, elem_bytes, is_contig);
        FaultReport elem_report{};
        inject_rc = inject_bitflip_scalar(elem_ptr, view.dtype, spec, rng, &elem_report);
        if (inject_rc != StatusCode::Ok) {
            break;
        }
        out_report.elements_mutated += elem_report.elements_mutated;
        out_report.bits_flipped += elem_report.bits_flipped;
        out_report.nan_inf_induced += elem_report.nan_inf_induced;
        out_report.subnormals_induced += elem_report.subnormals_induced;
    }

    const std::uint64_t end_ns = hal::monotonic_ns();
    out_report.elapsed_ns = (end_ns >= start_ns) ? (end_ns - start_ns) : 0U;
    out_report.status = inject_rc;
    return inject_rc;
}

} // namespace kshar::fault
