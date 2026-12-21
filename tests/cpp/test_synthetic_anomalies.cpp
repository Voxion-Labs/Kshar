// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/kshar.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

int test_stuck_bit_model() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::TensorView;
    using kshar::fault::BitRegion;
    using kshar::fault::FaultReport;
    using kshar::fault::StuckBitSpec;

    std::array<float, 16> zeros{};
    TensorView tv{};
    tv.data = zeros.data();
    tv.dtype = DType::Float32;
    tv.ndim = 1U;
    tv.writable = true;
    tv.shape = {16};
    tv.byte_strides = {static_cast<std::int64_t>(sizeof(float))};

    StuckBitSpec stuck1{};
    stuck1.region = BitRegion::Sign;
    stuck1.stuck_to_one = true;
    stuck1.cell_count = 6U;

    kshar::DeterministicRng rng(1001ULL);
    FaultReport rep{};
    KSHAR_CHECK(kshar::fault::apply_stuck_bit_faults(tv, stuck1, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated == 6U);
    KSHAR_CHECK(rep.bits_flipped == 6U);

    // Repeating stuck-at-1 on elements already set to 1 causes zero extra flips.
    std::array<float, 8> negs{};
    negs.fill(-1.0F);
    TensorView neg_tv = tv;
    neg_tv.data = negs.data();
    neg_tv.shape = {8};
    FaultReport idemp_rep{};
    KSHAR_CHECK(kshar::fault::apply_stuck_bit_faults(neg_tv, stuck1, rng, idemp_rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(idemp_rep.elements_mutated == 0U);
    KSHAR_CHECK(idemp_rep.bits_flipped == 0U);

    // Stuck-at-0 flips negative sign bits back to positive.
    StuckBitSpec stuck0{};
    stuck0.region = BitRegion::ExplicitBit;
    stuck0.explicit_bit_index = 31U;
    stuck0.stuck_to_one = false;
    stuck0.cell_count = 8U;
    KSHAR_CHECK(kshar::fault::apply_stuck_bit_faults(neg_tv, stuck0, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated == 8U);
    for (const float v : negs) {
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(v) == std::bit_cast<std::uint32_t>(1.0F));
    }

    // Clustered stuck-bit deterministic replay.
    std::array<float, 128> cl_a{};
    std::array<float, 128> cl_b{};
    TensorView tv_a = tv;
    tv_a.data = cl_a.data();
    tv_a.shape = {128};
    TensorView tv_b = tv_a;
    tv_b.data = cl_b.data();

    StuckBitSpec clustered{};
    clustered.region = BitRegion::Sign;
    clustered.stuck_to_one = true;
    clustered.cell_count = 12U;
    clustered.spatial_clustering = 0.85;
    kshar::DeterministicRng r_a(555ULL);
    kshar::DeterministicRng r_b(555ULL);
    FaultReport rep_a{};
    FaultReport rep_b{};
    KSHAR_CHECK(kshar::fault::apply_stuck_bit_faults(tv_a, clustered, r_a, rep_a) ==
                StatusCode::Ok);
    KSHAR_CHECK(kshar::fault::apply_stuck_bit_faults(tv_b, clustered, r_b, rep_b) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep_a.elements_mutated == 12U);
    for (std::size_t i = 0U; i < cl_a.size(); ++i) {
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(cl_a[i]) ==
                    std::bit_cast<std::uint32_t>(cl_b[i]));
    }

    StuckBitSpec bad_cluster{};
    bad_cluster.spatial_clustering = 1.5;
    KSHAR_CHECK(kshar::fault::apply_stuck_bit_faults(tv, bad_cluster, r_a, rep_a) ==
                StatusCode::InvalidArgument);
    return 0;
}

int test_burst_fault_model() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::TensorView;
    using kshar::fault::BurstFaultSpec;
    using kshar::fault::FaultReport;

    std::array<float, 32> buf_a{};
    std::array<float, 32> buf_b{};
    buf_a.fill(1.0F);
    buf_b.fill(1.0F);

    TensorView tv_a{};
    tv_a.data = buf_a.data();
    tv_a.dtype = DType::Float32;
    tv_a.ndim = 1U;
    tv_a.writable = true;
    tv_a.shape = {32};
    tv_a.byte_strides = {static_cast<std::int64_t>(sizeof(float))};

    TensorView tv_b = tv_a;
    tv_b.data = buf_b.data();

    BurstFaultSpec solid{};
    solid.burst_bit_width = 4U;
    solid.adjacent_elements = 3U;
    solid.burst_count = 2U;
    solid.random_burst_mask = false;

    kshar::DeterministicRng r_a(888ULL);
    kshar::DeterministicRng r_b(888ULL);
    FaultReport rep_a{};
    FaultReport rep_b{};
    KSHAR_CHECK(kshar::fault::apply_burst_faults(tv_a, solid, r_a, rep_a) == StatusCode::Ok);
    KSHAR_CHECK(kshar::fault::apply_burst_faults(tv_b, solid, r_b, rep_b) == StatusCode::Ok);
    KSHAR_CHECK(rep_a.elements_mutated == 6U);
    KSHAR_CHECK(rep_a.bits_flipped == 24U);

    for (std::size_t i = 0U; i < buf_a.size(); ++i) {
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(buf_a[i]) ==
                    std::bit_cast<std::uint32_t>(buf_b[i]));
    }

    BurstFaultSpec bad_burst{};
    bad_burst.burst_bit_width = 0U;
    KSHAR_CHECK(kshar::fault::apply_burst_faults(tv_a, bad_burst, r_a, rep_a) ==
                StatusCode::InvalidArgument);
    return 0;
}

int test_precision_decay() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::TensorView;
    using kshar::fault::FaultReport;
    using kshar::fault::PrecisionDecaySpec;
    using kshar::fault::RoundingMode;

    // FP32 -> FP16 NearestEven + FTZ + Inf overflow.
    std::array<float, 4> fp16_test = {
        1.0F,
        1.00024414F,
        70000.0F,
        1.0e-8F,
    };
    TensorView tv{};
    tv.data = fp16_test.data();
    tv.dtype = DType::Float32;
    tv.ndim = 1U;
    tv.writable = true;
    tv.shape = {4};
    tv.byte_strides = {static_cast<std::int64_t>(sizeof(float))};

    PrecisionDecaySpec fp16_spec{};
    fp16_spec.simulated_dtype = DType::Float16;
    fp16_spec.rounding = RoundingMode::NearestEven;
    fp16_spec.flush_subnormals_to_zero = true;

    kshar::DeterministicRng rng(42ULL);
    FaultReport rep{};
    KSHAR_CHECK(kshar::fault::apply_precision_decay(tv, fp16_spec, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(fp16_test[0]) == std::bit_cast<std::uint32_t>(1.0F));
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(fp16_test[1]) == std::bit_cast<std::uint32_t>(1.0F));
    KSHAR_CHECK(std::isinf(fp16_test[2]));
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(fp16_test[3]) == std::bit_cast<std::uint32_t>(0.0F));
    KSHAR_CHECK(rep.nan_inf_induced == 1U);

    // FP32 -> BFloat16 truncation zeros the bottom 16 bits of IEEE FP32.
    std::array<float, 2> bf16_test = {1.234567F, -9.87654F};
    TensorView bf_tv = tv;
    bf_tv.data = bf16_test.data();
    bf_tv.shape = {2};
    PrecisionDecaySpec bf16_spec{};
    bf16_spec.simulated_dtype = DType::BFloat16;
    bf16_spec.rounding = RoundingMode::TruncateZero;
    KSHAR_CHECK(kshar::fault::apply_precision_decay(bf_tv, bf16_spec, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK((std::bit_cast<std::uint32_t>(bf16_test[0]) & 0xFFFFU) == 0U);
    KSHAR_CHECK((std::bit_cast<std::uint32_t>(bf16_test[1]) & 0xFFFFU) == 0U);

    // OFP8 E4M3FN saturates at +-448.0 instead of Inf.
    std::array<float, 2> e4m3_test = {500.0F, -500.0F};
    TensorView e4_tv = bf_tv;
    e4_tv.data = e4m3_test.data();
    PrecisionDecaySpec e4m3_spec{};
    e4m3_spec.simulated_dtype = DType::Float8E4M3;
    KSHAR_CHECK(kshar::fault::apply_precision_decay(e4_tv, e4m3_spec, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(e4m3_test[0]) ==
                std::bit_cast<std::uint32_t>(448.0F));
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(e4m3_test[1]) ==
                std::bit_cast<std::uint32_t>(-448.0F));
    KSHAR_CHECK(rep.nan_inf_induced == 0U);

    // Stochastic rounding into Float8E5M2 produces both grid endpoints across repeated draws.
    std::array<float, 64> stoch_vals{};
    stoch_vals.fill(1.125F);
    TensorView stoch_tv = tv;
    stoch_tv.data = stoch_vals.data();
    stoch_tv.shape = {64};
    PrecisionDecaySpec stoch_spec{};
    stoch_spec.simulated_dtype = DType::Float8E5M2;
    stoch_spec.rounding = RoundingMode::Stochastic;
    KSHAR_CHECK(kshar::fault::apply_precision_decay(stoch_tv, stoch_spec, rng, rep) ==
                StatusCode::Ok);
    bool saw_1_0 = false;
    bool saw_1_25 = false;
    for (const float v : stoch_vals) {
        if (std::bit_cast<std::uint32_t>(v) == std::bit_cast<std::uint32_t>(1.0F)) {
            saw_1_0 = true;
        }
        if (std::bit_cast<std::uint32_t>(v) == std::bit_cast<std::uint32_t>(1.25F)) {
            saw_1_25 = true;
        }
    }
    KSHAR_CHECK(saw_1_0 && saw_1_25);

    // Symmetric INT8 quantization + half drift_scale.
    std::array<float, 4> int8_vals = {-127.0F, 0.5F, 63.5F, 127.0F};
    TensorView i8_tv = tv;
    i8_tv.data = int8_vals.data();
    PrecisionDecaySpec i8_spec{};
    i8_spec.simulated_dtype = DType::Int8;
    i8_spec.rounding = RoundingMode::NearestEven;
    i8_spec.drift_scale = 0.5;
    KSHAR_CHECK(kshar::fault::apply_precision_decay(i8_tv, i8_spec, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(int8_vals[1]) ==
                std::bit_cast<std::uint32_t>(0.25F));
    KSHAR_CHECK(std::bit_cast<std::uint32_t>(int8_vals[2]) ==
                std::bit_cast<std::uint32_t>(63.75F));

    PrecisionDecaySpec bad_scale{};
    bad_scale.drift_scale = -1.0;
    KSHAR_CHECK(kshar::fault::apply_precision_decay(tv, bad_scale, rng, rep) ==
                StatusCode::InvalidArgument);
    return 0;
}

int test_synthetic_anomalies_and_campaign() {
    using kshar::DType;
    using kshar::StatusCode;
    using kshar::TensorView;
    using kshar::fault::FaultCampaignSpec;
    using kshar::fault::FaultKind;
    using kshar::fault::FaultReport;
    using kshar::fault::SyntheticAnomalySpec;

    kshar::DeterministicRng rng(20261221ULL);

    // NanCascade.
    std::array<float, 32> nan_buf{};
    nan_buf.fill(2.5F);
    TensorView nan_tv{};
    nan_tv.data = nan_buf.data();
    nan_tv.dtype = DType::Float32;
    nan_tv.ndim = 1U;
    nan_tv.writable = true;
    nan_tv.shape = {32};
    nan_tv.byte_strides = {static_cast<std::int64_t>(sizeof(float))};

    SyntheticAnomalySpec nan_spec{};
    nan_spec.kind = FaultKind::NanCascade;
    nan_spec.target_count = 3U;
    nan_spec.tile_size = 4U;
    nan_spec.quiet_nan = true;

    FaultReport rep{};
    KSHAR_CHECK(kshar::fault::apply_synthetic_anomaly(nan_tv, nan_spec, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated >= 3U);
    KSHAR_CHECK(rep.nan_inf_induced == rep.elements_mutated);

    // SubnormalStorm.
    std::array<float, 16> sub_buf{};
    sub_buf.fill(-3.0F);
    TensorView sub_tv = nan_tv;
    sub_tv.data = sub_buf.data();
    sub_tv.shape = {16};

    SyntheticAnomalySpec sub_spec{};
    sub_spec.kind = FaultKind::SubnormalStorm;
    sub_spec.target_count = 5U;
    sub_spec.intensity = 1.0;
    KSHAR_CHECK(kshar::fault::apply_synthetic_anomaly(sub_tv, sub_spec, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated == 5U);
    KSHAR_CHECK(rep.subnormals_induced == 5U);

    // ReductionScramble pure multiset permutation (intensity == 0.0).
    std::array<float, 16> scr_buf{};
    for (std::size_t i = 0U; i < scr_buf.size(); ++i) {
        scr_buf[i] = static_cast<float>(i + 1U);
    }
    std::array<float, 16> orig_copy = scr_buf;
    TensorView scr_tv = sub_tv;
    scr_tv.data = scr_buf.data();

    SyntheticAnomalySpec scr_spec{};
    scr_spec.kind = FaultKind::ReductionScramble;
    scr_spec.tile_size = 8U;
    scr_spec.target_count = 2U;
    scr_spec.intensity = 0.0;
    KSHAR_CHECK(kshar::fault::apply_synthetic_anomaly(scr_tv, scr_spec, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.nan_inf_induced == 0U);
    KSHAR_CHECK(scr_buf != orig_copy);
    std::sort(scr_buf.begin(), scr_buf.end());
    for (std::size_t i = 0U; i < scr_buf.size(); ++i) {
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(scr_buf[i]) ==
                    std::bit_cast<std::uint32_t>(orig_copy[i]));
    }

    // Campaign execution on strided 2x4 slice leaves skipped sentinel elements untouched.
    std::array<float, 16> strided_backing{};
    for (std::size_t i = 0U; i < strided_backing.size(); ++i) {
        strided_backing[i] = -static_cast<float>(i + 1U);
    }
    TensorView strided_tv{};
    strided_tv.data = strided_backing.data();
    strided_tv.dtype = DType::Float32;
    strided_tv.ndim = 2U;
    strided_tv.writable = true;
    strided_tv.shape = {2, 4};
    strided_tv.byte_strides = {32, 8};

    FaultCampaignSpec campaign{};
    campaign.kind = FaultKind::StuckAtZero;
    campaign.stuck_bit.region = kshar::fault::BitRegion::Sign;
    campaign.stuck_bit.cell_count = 8U;
    KSHAR_CHECK(kshar::fault::execute_fault_campaign(strided_tv, campaign, rng, rep) ==
                StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated == 8U);
    for (std::size_t i = 0U; i < strided_backing.size(); ++i) {
        const float expected =
            ((i % 2U) == 0U) ? static_cast<float>(i + 1U) : -static_cast<float>(i + 1U);
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(strided_backing[i]) ==
                    std::bit_cast<std::uint32_t>(expected));
    }

    // BitRot campaign preserves finite values cleanly.
    std::array<double, 16> rot_buf{};
    rot_buf.fill(3.14159);
    TensorView rot_tv = sub_tv;
    rot_tv.data = rot_buf.data();
    rot_tv.dtype = DType::Float64;
    rot_tv.byte_strides = {static_cast<std::int64_t>(sizeof(double))};
    campaign.kind = FaultKind::BitRot;
    campaign.anomaly.target_count = 4U;
    campaign.anomaly.intensity = 1.0;
    KSHAR_CHECK(kshar::fault::execute_fault_campaign(rot_tv, campaign, rng, rep) == StatusCode::Ok);
    KSHAR_CHECK(rep.elements_mutated == 4U);
    KSHAR_CHECK(rep.bits_flipped == 4U);
    KSHAR_CHECK(rep.nan_inf_induced == 0U);
    return 0;
}

} // namespace

int main() {
    if (test_stuck_bit_model() != 0) {
        return 1;
    }
    if (test_burst_fault_model() != 0) {
        return 1;
    }
    if (test_precision_decay() != 0) {
        return 1;
    }
    if (test_synthetic_anomalies_and_campaign() != 0) {
        return 1;
    }
    return 0;
}
