// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/types.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

using kshar::DeterministicRng;
using kshar::DType;
using kshar::SeedKey;
using kshar::StatusCode;
using kshar::TensorView;
using kshar::fault::BitFlipSpec;
using kshar::fault::BitRegion;
using kshar::fault::FaultReport;
using kshar::fault::FloatBitLayout;

constexpr std::array<DType, 10> kAllDtypes{{
    DType::Float64,
    DType::Float32,
    DType::Float16,
    DType::BFloat16,
    DType::Float8E4M3,
    DType::Float8E5M2,
    DType::Int32,
    DType::Int16,
    DType::Int8,
    DType::UInt8,
}};

int test_bit_region_masks_across_all_dtypes() {
    for (const DType dtype : kAllDtypes) {
        const FloatBitLayout layout = kshar::fault::float_bit_layout(dtype);
        KSHAR_CHECK(layout.total_bits == kshar::dtype_size_bytes(dtype) * 8U);

        BitFlipSpec any_spec{};
        any_spec.region = BitRegion::Any;
        DeterministicRng rng_a(0x123456789ABCDEF0ULL);
        DeterministicRng rng_b(0x123456789ABCDEF0ULL);
        std::uint64_t mask_a = 0ULL;
        std::uint64_t mask_b = 0ULL;
        KSHAR_CHECK(kshar::fault::resolve_bit_mask(dtype, any_spec, rng_a, mask_a) ==
                    StatusCode::Ok);
        KSHAR_CHECK(kshar::fault::resolve_bit_mask(dtype, any_spec, rng_b, mask_b) ==
                    StatusCode::Ok);
        KSHAR_CHECK(mask_a == mask_b);
        KSHAR_CHECK(std::popcount(mask_a) == 1);

        BitFlipSpec exp_spec{};
        exp_spec.region = BitRegion::Exponent;
        std::uint64_t exp_mask = 0ULL;
        const StatusCode exp_rc = kshar::fault::resolve_bit_mask(dtype, exp_spec, rng_a, exp_mask);
        if (kshar::dtype_is_floating(dtype)) {
            KSHAR_CHECK(exp_rc == StatusCode::Ok);
            KSHAR_CHECK(std::popcount(exp_mask) == 1);
            const std::uint64_t allowed =
                kshar::fault::dtype_bitmask(layout.exponent_bits) << layout.mantissa_bits;
            KSHAR_CHECK((exp_mask & allowed) == exp_mask);
        } else {
            KSHAR_CHECK(exp_rc == StatusCode::UnsupportedDType);
        }

        BitFlipSpec bad_explicit{};
        bad_explicit.region = BitRegion::ExplicitBit;
        bad_explicit.explicit_bit_index = layout.total_bits;
        std::uint64_t bad_mask = 0ULL;
        KSHAR_CHECK(kshar::fault::resolve_bit_mask(dtype, bad_explicit, rng_a, bad_mask) ==
                    StatusCode::OutOfBounds);

        BitFlipSpec good_explicit{};
        good_explicit.region = BitRegion::ExplicitBit;
        good_explicit.explicit_bit_index = static_cast<std::uint8_t>(layout.total_bits - 1U);
        std::uint64_t msb_mask = 0ULL;
        KSHAR_CHECK(kshar::fault::resolve_bit_mask(dtype, good_explicit, rng_a, msb_mask) ==
                    StatusCode::Ok);
        KSHAR_CHECK(msb_mask == (1ULL << (layout.total_bits - 1U)));
    }
    return 0;
}

int test_seed_key_substream_orthogonality_and_determinism() {
    const SeedKey k1{0x9E3779B97F4A7C15ULL, 1ULL, 0U, 0U};
    const SeedKey k2{0x9E3779B97F4A7C15ULL, 1ULL, 1U, 0U};
    const SeedKey k3{0x9E3779B97F4A7C15ULL, 1ULL, 0U, 1U};

    DeterministicRng r1a(k1);
    DeterministicRng r1b(k1);
    DeterministicRng r2(k2);
    DeterministicRng r3(k3);

    KSHAR_CHECK(r1a.next_u64() == r1b.next_u64());
    const std::uint64_t v1 = r1a.next_u64();
    const std::uint64_t v2 = r2.next_u64();
    const std::uint64_t v3 = r3.next_u64();
    KSHAR_CHECK(v1 != v2);
    KSHAR_CHECK(v1 != v3);
    KSHAR_CHECK(v2 != v3);
    return 0;
}

int test_strided_guards_and_negative_strides() {
    // 4 rows x 3 cols nested in padded storage with sentinel guard columns.
    constexpr std::size_t kRows = 4U;
    constexpr std::size_t kCols = 3U;
    constexpr std::size_t kRowStride = 5U;
    constexpr float kSentinel = -999.25F;

    std::vector<float> buf_a(kRows * kRowStride, kSentinel);
    std::vector<float> buf_b(kRows * kRowStride, kSentinel);
    for (std::size_t r = 0U; r < kRows; ++r) {
        for (std::size_t c = 0U; c < kCols; ++c) {
            const float val = 2.0F + static_cast<float>(r * kCols + c);
            buf_a[r * kRowStride + c] = val;
            buf_b[r * kRowStride + c] = val;
        }
    }

    TensorView tv_a{};
    tv_a.data = buf_a.data();
    tv_a.dtype = DType::Float32;
    tv_a.ndim = 2U;
    tv_a.writable = true;
    tv_a.shape[0] = static_cast<std::int64_t>(kRows);
    tv_a.shape[1] = static_cast<std::int64_t>(kCols);
    tv_a.byte_strides[0] = static_cast<std::int64_t>(kRowStride * sizeof(float));
    tv_a.byte_strides[1] = static_cast<std::int64_t>(sizeof(float));

    TensorView tv_b = tv_a;
    tv_b.data = buf_b.data();

    BitFlipSpec spec{};
    spec.region = BitRegion::Exponent;
    spec.target_count = 6U;
    spec.bits_per_element = 1U;

    DeterministicRng rng_a(0xCAFEBABEULL);
    DeterministicRng rng_b(0xCAFEBABEULL);
    FaultReport rep_a{};
    FaultReport rep_b{};
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(tv_a, spec, rng_a, rep_a) == StatusCode::Ok);
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(tv_b, spec, rng_b, rep_b) == StatusCode::Ok);
    KSHAR_CHECK(rep_a.elements_mutated == 6U);
    KSHAR_CHECK(rep_a.bits_flipped == rep_b.bits_flipped);
    KSHAR_CHECK(buf_a == buf_b);

    // Ensure padded sentinel columns remain untouched.
    for (std::size_t r = 0U; r < kRows; ++r) {
        for (std::size_t c = kCols; c < kRowStride; ++c) {
            KSHAR_CHECK(std::bit_cast<std::uint32_t>(buf_a[r * kRowStride + c]) ==
                        std::bit_cast<std::uint32_t>(kSentinel));
        }
    }

    // Read-only view must be rejected before touching memory.
    TensorView ro_tv = tv_a;
    ro_tv.writable = false;
    FaultReport ro_rep{};
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(ro_tv, spec, rng_a, ro_rep) ==
                StatusCode::ReadOnlyBuffer);

    // Negative reversed-axis stride must resolve elements strictly within bounds.
    std::array<double, 8> rev_arr{1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0};
    TensorView rev_tv{};
    rev_tv.data = &rev_arr[7];
    rev_tv.dtype = DType::Float64;
    rev_tv.ndim = 1U;
    rev_tv.writable = true;
    rev_tv.shape[0] = 8;
    rev_tv.byte_strides[0] = -static_cast<std::int64_t>(sizeof(double));
    FaultReport rev_rep{};
    DeterministicRng rng_rev(42ULL);
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(rev_tv, spec, rng_rev, rev_rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rev_rep.elements_mutated == 6U);
    return 0;
}

int test_precision_decay_all_target_formats() {
    std::array<float, 16> base{};
    for (std::size_t i = 0U; i < base.size(); ++i) {
        base[i] = -3.75F + static_cast<float>(i) * 0.512345F;
    }

    const std::array<DType, 4> sim_targets{{
        DType::Float16,
        DType::BFloat16,
        DType::Float8E4M3,
        DType::Int8,
    }};
    for (const DType target : sim_targets) {
        std::array<float, 16> work = base;
        TensorView tv{};
        tv.data = work.data();
        tv.dtype = DType::Float32;
        tv.ndim = 1U;
        tv.writable = true;
        tv.shape[0] = static_cast<std::int64_t>(work.size());
        tv.byte_strides[0] = static_cast<std::int64_t>(sizeof(float));

        kshar::fault::PrecisionDecaySpec decay{};
        decay.simulated_dtype = target;
        decay.rounding = kshar::fault::RoundingMode::NearestEven;
        decay.drift_scale = 1.0;

        DeterministicRng rng(99ULL);
        FaultReport rep{};
        KSHAR_CHECK(kshar::fault::apply_precision_decay(tv, decay, rng, rep) == StatusCode::Ok);
        KSHAR_CHECK(rep.total_elements == 16U);
        for (const float v : work) {
            KSHAR_CHECK(std::bit_cast<std::uint32_t>(v) != 0xFFFFFFFFU);
        }
    }
    return 0;
}

} // namespace

int main() {
    if (test_bit_region_masks_across_all_dtypes() != 0) {
        return 1;
    }
    if (test_seed_key_substream_orthogonality_and_determinism() != 0) {
        return 1;
    }
    if (test_strided_guards_and_negative_strides() != 0) {
        return 1;
    }
    if (test_precision_decay_all_target_formats() != 0) {
        return 1;
    }
    return 0;
}
