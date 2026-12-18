// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/types.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <vector>

namespace kshar {
namespace {

constexpr UInt128 kPcg64Mult{0x4385DF649FCCF645ULL, 0x2360ED051FC65DA4ULL};
constexpr double kTwoPi = 6.28318530717958647692;

[[nodiscard]] constexpr UInt128 add128(UInt128 a, UInt128 b) noexcept {
    const std::uint64_t lo = a.lo + b.lo;
    const std::uint64_t carry = lo < a.lo ? 1ULL : 0ULL;
    const std::uint64_t hi = a.hi + b.hi + carry;
    return UInt128{lo, hi};
}

[[nodiscard]] constexpr UInt128 mul128(UInt128 a, UInt128 b) noexcept {
    const std::uint64_t a0 = a.lo & 0xFFFFFFFFULL;
    const std::uint64_t a1 = a.lo >> 32U;
    const std::uint64_t b0 = b.lo & 0xFFFFFFFFULL;
    const std::uint64_t b1 = b.lo >> 32U;

    const std::uint64_t p00 = a0 * b0;
    const std::uint64_t p01 = a0 * b1;
    const std::uint64_t p10 = a1 * b0;
    const std::uint64_t p11 = a1 * b1;

    const std::uint64_t mid = (p00 >> 32U) + (p01 & 0xFFFFFFFFULL) + (p10 & 0xFFFFFFFFULL);
    const std::uint64_t lo = (p00 & 0xFFFFFFFFULL) | (mid << 32U);
    const std::uint64_t hi_lo = p11 + (p01 >> 32U) + (p10 >> 32U) + (mid >> 32U);
    const std::uint64_t hi = hi_lo + (a.lo * b.hi) + (a.hi * b.lo);
    return UInt128{lo, hi};
}

[[nodiscard]] constexpr std::uint64_t splitmix_step(std::uint64_t& state) noexcept {
    state += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

[[nodiscard]] constexpr std::uint64_t pcg_output_xsl_rr(UInt128 state) noexcept {
    const std::uint64_t xored = state.hi ^ state.lo;
    const auto rot = static_cast<int>(state.hi >> 58U);
    return std::rotr(xored, rot);
}

} // namespace

std::uint64_t SplitMix64::next_u64() noexcept {
    return splitmix_step(state_);
}

UInt128 derive_substream_key(const SeedKey& key) noexcept {
    std::uint64_t s0 = key.campaign_seed ^ 0xD6E8FEB86659FD93ULL;
    std::uint64_t s1 = key.run_id ^ 0xA0761D6478BD642FULL;
    const std::uint64_t packed =
        (static_cast<std::uint64_t>(key.worker_id) << 32U) | static_cast<std::uint64_t>(key.op_id);

    const std::uint64_t m0 = splitmix_step(s0);
    s1 ^= m0 + packed;
    const std::uint64_t m1 = splitmix_step(s1);
    s0 ^= m1;
    const std::uint64_t lo = splitmix_step(s0);
    const std::uint64_t hi = splitmix_step(s1) ^ lo;
    return UInt128{lo, hi};
}

Pcg64::Pcg64(std::uint64_t seed_val, std::uint64_t stream) noexcept {
    this->seed(seed_val, stream);
}

Pcg64::Pcg64(const SeedKey& key) noexcept {
    this->seed(key);
}

void Pcg64::seed(std::uint64_t seed_val, std::uint64_t stream) noexcept {
    std::uint64_t sm_state = seed_val;
    const std::uint64_t s_lo = splitmix_step(sm_state);
    const std::uint64_t s_hi = splitmix_step(sm_state);
    std::uint64_t sm_stream = stream ^ 0x85EBCA77C2B2AE63ULL;
    const std::uint64_t inc_lo = splitmix_step(sm_stream);
    const std::uint64_t inc_hi = splitmix_step(sm_stream);

    state_ = UInt128{0U, 0U};
    inc_ = UInt128{(inc_lo << 1U) | 1ULL, inc_hi};
    (void)next_u64();
    state_ = add128(state_, UInt128{s_lo, s_hi});
    (void)next_u64();
}

void Pcg64::seed(const SeedKey& key) noexcept {
    const UInt128 derived = derive_substream_key(key);
    this->seed(derived.lo, derived.hi);
}

std::uint64_t Pcg64::next_u64() noexcept {
    const UInt128 old_state = state_;
    state_ = add128(mul128(old_state, kPcg64Mult), inc_);
    return pcg_output_xsl_rr(old_state);
}

void Pcg64::advance(std::uint64_t delta) noexcept {
    UInt128 acc_mult{1ULL, 0ULL};
    UInt128 acc_plus{0ULL, 0ULL};
    UInt128 cur_mult = kPcg64Mult;
    UInt128 cur_plus = inc_;

    std::uint64_t remaining = delta;
    while (remaining > 0U) {
        if ((remaining & 1ULL) != 0ULL) {
            acc_mult = mul128(acc_mult, cur_mult);
            acc_plus = add128(mul128(acc_plus, cur_mult), cur_plus);
        }
        cur_plus = mul128(add128(cur_mult, UInt128{1ULL, 0ULL}), cur_plus);
        cur_mult = mul128(cur_mult, cur_mult);
        remaining >>= 1U;
    }
    state_ = add128(mul128(acc_mult, state_), acc_plus);
}

DeterministicRng::DeterministicRng(std::uint64_t seed_val) noexcept : engine_(seed_val) {}

DeterministicRng::DeterministicRng(const SeedKey& key) noexcept : engine_(key) {}

void DeterministicRng::reseed(std::uint64_t seed_val) noexcept {
    engine_.seed(seed_val);
    has_spare_ = false;
    spare_ = 0.0;
}

void DeterministicRng::reseed(const SeedKey& key) noexcept {
    engine_.seed(key);
    has_spare_ = false;
    spare_ = 0.0;
}

std::uint64_t DeterministicRng::next_u64() noexcept {
    return engine_.next_u64();
}

std::uint32_t DeterministicRng::next_u32() noexcept {
    return static_cast<std::uint32_t>(engine_.next_u64() >> 32U);
}

double DeterministicRng::next_unit_f64() noexcept {
    return static_cast<double>(engine_.next_u64() >> 11U) * 0x1.0p-53;
}

float DeterministicRng::next_unit_f32() noexcept {
    return static_cast<float>(next_u32() >> 8U) * 0x1.0p-24F;
}

std::uint64_t DeterministicRng::uniform_index(std::uint64_t bound) noexcept {
    if (bound <= 1U) {
        return 0U;
    }
    // Lemire's nearly-divisionless unbiased bounded integer generation.
    const UInt128 prod_init = mul128(UInt128{engine_.next_u64(), 0U}, UInt128{bound, 0U});
    std::uint64_t hi = prod_init.hi;
    std::uint64_t lo = prod_init.lo;
    if (lo < bound) {
        const std::uint64_t threshold = (~bound + 1ULL) % bound;
        while (lo < threshold) {
            const UInt128 prod = mul128(UInt128{engine_.next_u64(), 0U}, UInt128{bound, 0U});
            hi = prod.hi;
            lo = prod.lo;
        }
    }
    return hi;
}

bool DeterministicRng::bernoulli(double probability) noexcept {
    if (probability <= 0.0) {
        return false;
    }
    if (probability >= 1.0) {
        return true;
    }
    return next_unit_f64() < probability;
}

double DeterministicRng::normal_f64() noexcept {
    if (has_spare_) {
        has_spare_ = false;
        return spare_;
    }
    const double u1 = 1.0 - next_unit_f64();
    const double u2 = next_unit_f64();
    const double mag = std::sqrt(-2.0 * std::log(u1));
    const double angle = kTwoPi * u2;
    spare_ = mag * std::sin(angle);
    has_spare_ = true;
    return mag * std::cos(angle);
}

void DeterministicRng::advance(std::uint64_t delta) noexcept {
    engine_.advance(delta);
    has_spare_ = false;
    spare_ = 0.0;
}

StatusCode DeterministicRng::sample_unique_indices(std::uint64_t population, std::size_t count,
                                                   std::vector<std::uint64_t>& out) noexcept {
    out.clear();
    if (count == 0U) {
        return StatusCode::Ok;
    }
    if (population == std::numeric_limits<std::uint64_t>::max() ||
        static_cast<std::uint64_t>(count) > population) {
        return StatusCode::InvalidArgument;
    }

    try {
        // Floyd's Algorithm F2: O(count) time and O(count) space with zero retries.
        std::unordered_set<std::uint64_t> seen;
        seen.reserve(count);
        out.reserve(count);

        const std::uint64_t start = population - static_cast<std::uint64_t>(count);
        for (std::uint64_t j = start; j < population; ++j) {
            const std::uint64_t t = uniform_index(j + 1U);
            if (seen.insert(t).second) {
                out.push_back(t);
            } else {
                seen.insert(j);
                out.push_back(j);
            }
        }
        std::sort(out.begin(), out.end());
        return StatusCode::Ok;
    } catch (...) {
        out.clear();
        return StatusCode::MemoryLimitExceeded;
    }
}

} // namespace kshar
