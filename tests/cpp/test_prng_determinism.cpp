// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/types.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

int test_splitmix64() {
    kshar::SplitMix64 sm_a(0ULL);
    kshar::SplitMix64 sm_b(0ULL);
    kshar::SplitMix64 sm_c(1ULL);

    for (std::size_t i = 0U; i < 32U; ++i) {
        const std::uint64_t va = sm_a.next_u64();
        const std::uint64_t vb = sm_b.next_u64();
        const std::uint64_t vc = sm_c.next_u64();
        KSHAR_CHECK(va == vb);
        KSHAR_CHECK(va != vc);
        KSHAR_CHECK(sm_a.state() == sm_b.state());
    }
    return 0;
}

int test_substream_bijection() {
    const kshar::SeedKey k0{0x123456789ABCDEF0ULL, 7ULL, 2U, 5U};
    const kshar::SeedKey k1{0x123456789ABCDEF1ULL, 7ULL, 2U, 5U};
    const kshar::SeedKey k2{0x123456789ABCDEF0ULL, 8ULL, 2U, 5U};
    const kshar::SeedKey k3{0x123456789ABCDEF0ULL, 7ULL, 3U, 5U};
    const kshar::SeedKey k4{0x123456789ABCDEF0ULL, 7ULL, 2U, 6U};

    const std::array<kshar::UInt128, 5> keys = {
        kshar::derive_substream_key(k0),
        kshar::derive_substream_key(k1),
        kshar::derive_substream_key(k2),
        kshar::derive_substream_key(k3),
        kshar::derive_substream_key(k4),
    };

    KSHAR_CHECK(keys[0] == kshar::derive_substream_key(k0));

    for (std::size_t i = 0U; i < keys.size(); ++i) {
        KSHAR_CHECK(keys[i].lo != 0U || keys[i].hi != 0U);
        for (std::size_t j = i + 1U; j < keys.size(); ++j) {
            KSHAR_CHECK(keys[i] != keys[j]);
        }
    }

    const kshar::UInt128 zero_a = kshar::derive_substream_key(kshar::SeedKey{0ULL, 0ULL, 0U, 0U});
    const kshar::UInt128 zero_b = kshar::derive_substream_key(kshar::SeedKey{0ULL, 0ULL, 0U, 1U});
    KSHAR_CHECK(zero_a != zero_b);
    return 0;
}

int test_pcg64_jump_ahead() {
    constexpr std::uint64_t kSeed = 0xCAFEBABE13572468ULL;
    constexpr std::uint64_t kStream = 0x9E3779B97F4A7C15ULL;
    const std::array<std::uint64_t, 10> deltas = {
        0ULL, 1ULL, 2ULL, 7ULL, 15ULL, 63ULL, 64ULL, 65ULL, 511ULL, 1024ULL,
    };

    for (const std::uint64_t delta : deltas) {
        kshar::Pcg64 jumped(kSeed, kStream);
        kshar::Pcg64 stepped(kSeed, kStream);

        for (std::uint64_t i = 0U; i < delta; ++i) {
            (void)stepped.next_u64();
        }
        jumped.advance(delta);

        KSHAR_CHECK(jumped.state() == stepped.state());
        KSHAR_CHECK(jumped.increment() == stepped.increment());
        for (std::size_t k = 0U; k < 8U; ++k) {
            KSHAR_CHECK(jumped.next_u64() == stepped.next_u64());
        }
    }

    kshar::Pcg64 comp_a(kSeed, kStream);
    comp_a.advance(12345ULL);
    comp_a.advance(67890ULL);

    kshar::Pcg64 comp_b(kSeed, kStream);
    comp_b.advance(12345ULL + 67890ULL);
    KSHAR_CHECK(comp_a.state() == comp_b.state());
    KSHAR_CHECK(comp_a.next_u64() == comp_b.next_u64());

    kshar::Pcg64 stream_1(kSeed, 1ULL);
    kshar::Pcg64 stream_2(kSeed, 3ULL);
    KSHAR_CHECK(stream_1.next_u64() != stream_2.next_u64());
    return 0;
}

int test_deterministic_rng_replay_and_bounds() {
    const kshar::SeedKey key{999ULL, 17ULL, 4U, 2U};
    kshar::DeterministicRng r1(42ULL);
    kshar::DeterministicRng r2(42ULL);

    for (std::size_t i = 0U; i < 64U; ++i) {
        KSHAR_CHECK(r1.next_u64() == r2.next_u64());
        KSHAR_CHECK(r1.next_u32() == r2.next_u32());
        KSHAR_CHECK(std::bit_cast<std::uint64_t>(r1.next_unit_f64()) ==
                    std::bit_cast<std::uint64_t>(r2.next_unit_f64()));
        KSHAR_CHECK(std::bit_cast<std::uint32_t>(r1.next_unit_f32()) ==
                    std::bit_cast<std::uint32_t>(r2.next_unit_f32()));
        KSHAR_CHECK(r1.uniform_index(97ULL) == r2.uniform_index(97ULL));
        KSHAR_CHECK(r1.bernoulli(0.35) == r2.bernoulli(0.35));
        KSHAR_CHECK(std::bit_cast<std::uint64_t>(r1.normal_f64()) ==
                    std::bit_cast<std::uint64_t>(r2.normal_f64()));
    }

    // Verify reseed(SeedKey) clears any cached Box-Muller spare normal value.
    (void)r1.normal_f64();
    r1.reseed(key);
    kshar::DeterministicRng fresh(key);
    for (std::size_t i = 0U; i < 16U; ++i) {
        KSHAR_CHECK(std::bit_cast<std::uint64_t>(r1.normal_f64()) ==
                    std::bit_cast<std::uint64_t>(fresh.normal_f64()));
    }

    KSHAR_CHECK(r1.uniform_index(0ULL) == 0ULL);
    KSHAR_CHECK(r1.uniform_index(1ULL) == 0ULL);
    KSHAR_CHECK(!r1.bernoulli(0.0));
    KSHAR_CHECK(!r1.bernoulli(-0.5));
    KSHAR_CHECK(r1.bernoulli(1.0));
    KSHAR_CHECK(r1.bernoulli(2.0));
    KSHAR_CHECK(!r1.bernoulli(std::numeric_limits<double>::quiet_NaN()));

    for (std::size_t i = 0U; i < 2048U; ++i) {
        const double u64 = r1.next_unit_f64();
        const float u32 = r1.next_unit_f32();
        KSHAR_CHECK(u64 >= 0.0 && u64 < 1.0);
        KSHAR_CHECK(u32 >= 0.0F && u32 < 1.0F);
        KSHAR_CHECK(r1.uniform_index(13ULL) < 13ULL);
    }
    return 0;
}

int test_statistical_sanity() {
    kshar::DeterministicRng rng(20261218ULL);

    constexpr std::uint64_t kBuckets = 16ULL;
    constexpr std::size_t kDraws = 16000U;
    std::array<std::size_t, 16> hist{};
    for (std::size_t i = 0U; i < kDraws; ++i) {
        const std::uint64_t idx = rng.uniform_index(kBuckets);
        KSHAR_CHECK(idx < kBuckets);
        ++hist[static_cast<std::size_t>(idx)];
    }

    constexpr double kExpected = static_cast<double>(kDraws) / static_cast<double>(kBuckets);
    double chi_sq = 0.0;
    for (const std::size_t count : hist) {
        const double diff = static_cast<double>(count) - kExpected;
        chi_sq += (diff * diff) / kExpected;
    }
    KSHAR_CHECK(chi_sq < 50.0);

    constexpr std::size_t kNormDraws = 8000U;
    double sum = 0.0;
    double sum_sq = 0.0;
    for (std::size_t i = 0U; i < kNormDraws; ++i) {
        const double z = rng.normal_f64();
        KSHAR_CHECK(std::isfinite(z));
        sum += z;
        sum_sq += z * z;
    }
    const double mean = sum / static_cast<double>(kNormDraws);
    const double variance = (sum_sq / static_cast<double>(kNormDraws)) - (mean * mean);
    KSHAR_CHECK(std::abs(mean) < 0.08);
    KSHAR_CHECK(variance > 0.85 && variance < 1.15);
    return 0;
}

int test_floyd_sampling() {
    kshar::DeterministicRng rng_a(777ULL);
    kshar::DeterministicRng rng_b(777ULL);
    std::vector<std::uint64_t> out_a = {99ULL};

    KSHAR_CHECK(rng_a.sample_unique_indices(10ULL, 11U, out_a) ==
                kshar::StatusCode::InvalidArgument);
    KSHAR_CHECK(rng_a.sample_unique_indices(10ULL, 0U, out_a) == kshar::StatusCode::Ok);
    KSHAR_CHECK(out_a.empty());

    constexpr std::uint64_t kPopulation = 1'000'000ULL;
    constexpr std::size_t kCount = 256U;
    std::vector<std::uint64_t> out_b;
    KSHAR_CHECK(rng_a.sample_unique_indices(kPopulation, kCount, out_a) == kshar::StatusCode::Ok);
    KSHAR_CHECK(rng_b.sample_unique_indices(kPopulation, kCount, out_b) == kshar::StatusCode::Ok);
    KSHAR_CHECK(out_a.size() == kCount);
    KSHAR_CHECK(out_a == out_b);

    std::sort(out_a.begin(), out_a.end());
    KSHAR_CHECK(std::adjacent_find(out_a.begin(), out_a.end()) == out_a.end());
    for (const std::uint64_t val : out_a) {
        KSHAR_CHECK(val < kPopulation);
    }

    constexpr std::size_t kDense = 64U;
    std::vector<std::uint64_t> perm;
    KSHAR_CHECK(rng_a.sample_unique_indices(kDense, kDense, perm) == kshar::StatusCode::Ok);
    KSHAR_CHECK(perm.size() == kDense);
    std::sort(perm.begin(), perm.end());
    for (std::size_t i = 0U; i < kDense; ++i) {
        KSHAR_CHECK(perm[i] == static_cast<std::uint64_t>(i));
    }
    return 0;
}

} // namespace

int main() {
    if (test_splitmix64() != 0) {
        return 1;
    }
    if (test_substream_bijection() != 0) {
        return 1;
    }
    if (test_pcg64_jump_ahead() != 0) {
        return 1;
    }
    if (test_deterministic_rng_replay_and_bounds() != 0) {
        return 1;
    }
    if (test_statistical_sanity() != 0) {
        return 1;
    }
    if (test_floyd_sampling() != 0) {
        return 1;
    }
    return 0;
}
