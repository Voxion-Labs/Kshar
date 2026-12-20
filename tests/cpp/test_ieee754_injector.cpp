// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

bool has_valid_fp_layout(kshar::DType dt) noexcept {
    const auto layout = kshar::fault::float_bit_layout(dt);
    return (layout.sign_bits + layout.exponent_bits + layout.mantissa_bits) == layout.total_bits;
}

int test_layouts_and_classifiers() {
    using kshar::DType;
    using kshar::fault::is_bits_nan_or_inf;
    using kshar::fault::is_bits_subnormal;

    KSHAR_CHECK(has_valid_fp_layout(DType::Float64));
    KSHAR_CHECK(has_valid_fp_layout(DType::Float32));
    KSHAR_CHECK(has_valid_fp_layout(DType::Float16));
    KSHAR_CHECK(has_valid_fp_layout(DType::BFloat16));
    KSHAR_CHECK(has_valid_fp_layout(DType::Float8E4M3));
    KSHAR_CHECK(has_valid_fp_layout(DType::Float8E5M2));

    KSHAR_CHECK(is_bits_nan_or_inf(0x7FF0000000000000ULL, DType::Float64));
    KSHAR_CHECK(is_bits_nan_or_inf(0x7FF8000000000001ULL, DType::Float64));
    KSHAR_CHECK(is_bits_subnormal(0x0000000000000001ULL, DType::Float64));
    KSHAR_CHECK(!is_bits_nan_or_inf(0x3FF0000000000000ULL, DType::Float64));

    KSHAR_CHECK(is_bits_nan_or_inf(0x7F800000ULL, DType::Float32));
    KSHAR_CHECK(is_bits_nan_or_inf(0x7FC00000ULL, DType::Float32));
    KSHAR_CHECK(is_bits_subnormal(0x00000001ULL, DType::Float32));
    KSHAR_CHECK(!is_bits_subnormal(0x3F800000ULL, DType::Float32));

    KSHAR_CHECK(is_bits_nan_or_inf(0x7C00ULL, DType::Float16));
    KSHAR_CHECK(is_bits_nan_or_inf(0x7E00ULL, DType::Float16));
    KSHAR_CHECK(is_bits_subnormal(0x0001ULL, DType::Float16));

    KSHAR_CHECK(is_bits_nan_or_inf(0x7F80ULL, DType::BFloat16));
    KSHAR_CHECK(is_bits_subnormal(0x0001ULL, DType::BFloat16));

    // OFP8 E4M3FN has no Inf: 0x7E is finite max (448), while 0x7F and 0xFF are NaN.
    KSHAR_CHECK(!is_bits_nan_or_inf(0x7EULL, DType::Float8E4M3));
    KSHAR_CHECK(is_bits_nan_or_inf(0x7FULL, DType::Float8E4M3));
    KSHAR_CHECK(is_bits_nan_or_inf(0xFFULL, DType::Float8E4M3));
    KSHAR_CHECK(is_bits_subnormal(0x01ULL, DType::Float8E4M3));

    KSHAR_CHECK(is_bits_nan_or_inf(0x7CULL, DType::Float8E5M2));
    KSHAR_CHECK(is_bits_subnormal(0x01ULL, DType::Float8E5M2));

    KSHAR_CHECK(!is_bits_nan_or_inf(0xFFFFFFFFULL, DType::Int32));
    KSHAR_CHECK(!is_bits_subnormal(0x01ULL, DType::Int32));
    return 0;
}

int test_scalar_bit_injection() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::fault::BitFlipSpec;
    using kshar::fault::BitRegion;
    using kshar::fault::FaultReport;

    kshar::DeterministicRng rng(101ULL);

    float val = 1.0F;
    BitFlipSpec sign_spec{};
    sign_spec.region = BitRegion::Sign;
    FaultReport rep{};
    KSHAR_CHECK(kshar::fault::inject_bitflip_scalar(&val, DType::Float32, sign_spec, rng, &rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(val) == 0xBF800000U);
    KSHAR_CHECK(rep.elements_mutated == 1U);
    KSHAR_CHECK(rep.bits_flipped == 1U);
    KSHAR_CHECK(rep.nan_inf_induced == 0U);

    // Flipping ExponentMsb on 1.0F (0x3F800000) produces +Inf (0x7F800000).
    float exp_val = 1.0F;
    BitFlipSpec exp_msb_spec{};
    exp_msb_spec.region = BitRegion::ExponentMsb;
    KSHAR_CHECK(kshar::fault::inject_bitflip_scalar(&exp_val, DType::Float32, exp_msb_spec, rng,
                                                    &rep) == StatusCode::Ok);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(exp_val) == 0x7F800000U);
    KSHAR_CHECK(rep.nan_inf_induced == 1U);

    // Flipping bit 0 of 0.0F produces a subnormal float.
    float sub_val = 0.0F;
    BitFlipSpec lsb_spec{};
    lsb_spec.region = BitRegion::ExplicitBit;
    lsb_spec.explicit_bit_index = 0U;
    KSHAR_CHECK(kshar::fault::inject_bitflip_scalar(&sub_val, DType::Float32, lsb_spec, rng,
                                                    &rep) == StatusCode::Ok);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(sub_val) == 0x00000001U);
    KSHAR_CHECK(rep.subnormals_induced == 1U);

    // Multi-bit mantissa mask flips strictly 3 distinct bits inside [0, 23).
    BitFlipSpec multi_spec{};
    multi_spec.region = BitRegion::Mantissa;
    multi_spec.bits_per_element = 3U;
    std::uint64_t mask = 0ULL;
    KSHAR_CHECK(kshar::fault::resolve_bit_mask(DType::Float32, multi_spec, rng, mask) ==
                StatusCode::Ok);
    KSHAR_CHECK(std::popcount(mask) == 3);
    KSHAR_CHECK((mask & ~((1ULL << 23U) - 1ULL)) == 0ULL);

    // Error boundary checks.
    KSHAR_CHECK(kshar::fault::inject_bitflip_scalar(nullptr, DType::Float32, sign_spec, rng,
                                                    &rep) == StatusCode::InvalidArgument);
    BitFlipSpec bad_bits{};
    bad_bits.bits_per_element = 0U;
    KSHAR_CHECK(kshar::fault::resolve_bit_mask(DType::Float32, bad_bits, rng, mask) ==
                StatusCode::InvalidArgument);
    BitFlipSpec exp_spec{};
    exp_spec.region = BitRegion::Exponent;
    KSHAR_CHECK(kshar::fault::resolve_bit_mask(DType::Int32, exp_spec, rng, mask) ==
                StatusCode::UnsupportedDType);
    KSHAR_CHECK(kshar::fault::resolve_bit_mask(DType::UInt8, sign_spec, rng, mask) ==
                StatusCode::UnsupportedDType);
    BitFlipSpec oob_spec{};
    oob_spec.region = BitRegion::ExplicitBit;
    oob_spec.explicit_bit_index = 32U;
    KSHAR_CHECK(kshar::fault::resolve_bit_mask(DType::Float32, oob_spec, rng, mask) ==
                StatusCode::OutOfBounds);
    return 0;
}

int test_contiguous_tensor_kshot_and_rate() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::TensorView;
    using kshar::fault::BitFlipSpec;
    using kshar::fault::BitRegion;
    using kshar::fault::FaultReport;

    constexpr std::size_t kRows = 4U;
    constexpr std::size_t kCols = 8U;
    constexpr std::size_t kTotal = kRows * kCols;

    std::array<float, kTotal> buf_a{};
    std::array<float, kTotal> buf_b{};
    for (std::size_t i = 0U; i < kTotal; ++i) {
        buf_a[i] = static_cast<float>(i + 1U);
        buf_b[i] = static_cast<float>(i + 1U);
    }

    TensorView tv_a{};
    tv_a.data = buf_a.data();
    tv_a.dtype = DType::Float32;
    tv_a.ndim = 2U;
    tv_a.writable = true;
    tv_a.shape = {static_cast<std::int64_t>(kRows), static_cast<std::int64_t>(kCols)};
    tv_a.byte_strides = {
        static_cast<std::int64_t>(kCols * sizeof(float)),
        static_cast<std::int64_t>(sizeof(float)),
    };

    TensorView tv_b = tv_a;
    tv_b.data = buf_b.data();

    BitFlipSpec kshot{};
    kshot.region = BitRegion::Sign;
    kshot.target_count = 6U;

    kshar::DeterministicRng rng_a(777ULL);
    kshar::DeterministicRng rng_b(777ULL);
    FaultReport rep_a{};
    FaultReport rep_b{};
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(tv_a, kshot, rng_a, rep_a) == StatusCode::Ok);
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(tv_b, kshot, rng_b, rep_b) == StatusCode::Ok);
    KSHAR_CHECK(rep_a.total_elements == kTotal);
    KSHAR_CHECK(rep_a.elements_mutated == 6U);
    KSHAR_CHECK(rep_a.bits_flipped == 6U);

    std::size_t diff_count = 0U;
    for (std::size_t i = 0U; i < kTotal; ++i) {
        const std::uint32_t ua = std::bit_cast<std::uint32_t>(buf_a[i]);
        const std::uint32_t ub = std::bit_cast<std::uint32_t>(buf_b[i]);
        KSHAR_CHECK(ua == ub);
        if (ua != std::bit_cast<std::uint32_t>(static_cast<float>(i + 1U))) {
            ++diff_count;
        }
    }
    KSHAR_CHECK(diff_count == 6U);

    // Rate == 1.0 negates every remaining element deterministically.
    std::array<double, 16> d_buf{};
    for (std::size_t i = 0U; i < d_buf.size(); ++i) {
        d_buf[i] = static_cast<double>(i + 1U) * 1.5;
    }
    TensorView tv_d{};
    tv_d.data = d_buf.data();
    tv_d.dtype = DType::Float64;
    tv_d.ndim = 1U;
    tv_d.writable = true;
    tv_d.shape = {16};
    tv_d.byte_strides = {static_cast<std::int64_t>(sizeof(double))};

    BitFlipSpec full_rate{};
    full_rate.region = BitRegion::Sign;
    full_rate.injection_rate = 1.0;
    FaultReport rep_d{};
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(tv_d, full_rate, rng_a, rep_d) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep_d.elements_mutated == 16U);
    for (std::size_t i = 0U; i < d_buf.size(); ++i) {
        const double expected = -static_cast<double>(i + 1U) * 1.5;
        KSHAR_CHECK(std::bit_cast<std::uint64_t>(d_buf[i]) ==
                    std::bit_cast<std::uint64_t>(expected));
    }

    // Invalid injection rate checks.
    BitFlipSpec bad_rate{};
    bad_rate.injection_rate = std::numeric_limits<double>::quiet_NaN();
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(tv_d, bad_rate, rng_a, rep_d) ==
                StatusCode::InvalidArgument);
    return 0;
}

int test_strided_negative_and_readonly_views() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::TensorView;
    using kshar::fault::BitFlipSpec;
    using kshar::fault::BitRegion;
    using kshar::fault::FaultReport;

    // 24 floats; strided 3x4 view touches ONLY even indices (0, 2, ..., 22).
    std::array<float, 24> backing{};
    for (std::size_t i = 0U; i < backing.size(); ++i) {
        backing[i] = static_cast<float>(i + 1U);
    }

    TensorView strided{};
    strided.data = backing.data();
    strided.dtype = DType::Float32;
    strided.ndim = 2U;
    strided.writable = true;
    strided.shape = {3, 4};
    strided.byte_strides = {32, 8};
    KSHAR_CHECK(!strided.is_c_contiguous());

    BitFlipSpec sign_all{};
    sign_all.region = BitRegion::Sign;
    sign_all.injection_rate = 1.0;

    kshar::DeterministicRng rng(9001ULL);
    FaultReport rep{};
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(strided, sign_all, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.total_elements == 12U);
    KSHAR_CHECK(rep.elements_mutated == 12U);

    for (std::size_t i = 0U; i < backing.size(); ++i) {
        const float expected =
            ((i % 2U) == 0U) ? -static_cast<float>(i + 1U) : static_cast<float>(i + 1U);
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(backing[i]) ==
                    std::bit_cast<std::uint32_t>(expected));
    }

    // Negative stride reversed view over odd indices (11, 9, 7, 5, 3, 1) using k-shot = 6.
    TensorView neg_view{};
    neg_view.data = &backing[11];
    neg_view.dtype = DType::Float32;
    neg_view.ndim = 1U;
    neg_view.writable = true;
    neg_view.shape = {6};
    neg_view.byte_strides = {-8};

    BitFlipSpec neg_kshot{};
    neg_kshot.region = BitRegion::Sign;
    neg_kshot.target_count = 6U;
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(neg_view, neg_kshot, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated == 6U);
    for (std::size_t idx = 1U; idx <= 11U; idx += 2U) {
        const float expected = -static_cast<float>(idx + 1U);
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(backing[idx]) ==
                    std::bit_cast<std::uint32_t>(expected));
    }
    for (std::size_t idx = 13U; idx < backing.size(); idx += 2U) {
        const float expected = static_cast<float>(idx + 1U);
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(backing[idx]) ==
                    std::bit_cast<std::uint32_t>(expected));
    }

    // Read-only rejection & 0-D scalar view.
    TensorView ro_view = strided;
    ro_view.writable = false;
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(ro_view, sign_all, rng, rep) ==
                StatusCode::ReadOnlyBuffer);

    float scalar = 2.0F;
    TensorView scalar_view{};
    scalar_view.data = &scalar;
    scalar_view.dtype = DType::Float32;
    scalar_view.ndim = 0U;
    scalar_view.writable = true;
    KSHAR_CHECK(kshar::fault::inject_tensor_bitflips(scalar_view, sign_all, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.total_elements == 1U);
    KSHAR_CHECK(rep.elements_mutated == 1U);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(scalar) == std::bit_cast<std::uint32_t>(-2.0F));
    return 0;
}

} // namespace

int main() {
    if (test_layouts_and_classifiers() != 0) {
        return 1;
    }
    if (test_scalar_bit_injection() != 0) {
        return 1;
    }
    if (test_contiguous_tensor_kshot_and_rate() != 0) {
        return 1;
    }
    if (test_strided_negative_and_readonly_views() != 0) {
        return 1;
    }
    return 0;
}
