// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

namespace kshar {

inline constexpr std::size_t kCacheLineBytes = 64U;
inline constexpr std::size_t kMaxTensorDims = 8U;

enum class StatusCode : std::int32_t {
    Ok = 0,
    InvalidArgument = 1,
    OutOfBounds = 2,
    ReadOnlyBuffer = 3,
    UnsupportedDType = 4,
    InvalidStride = 5,
    AlignmentError = 6,
    Timeout = 7,
    MemoryLimitExceeded = 8,
    ThermalAbort = 9,
    SandboxFault = 10,
    PluginAbiMismatch = 11,
    PluginLoadFailed = 12,
    CorruptTrace = 13,
    IoError = 14,
    NotSupported = 15,
    InternalError = 16,
};

[[nodiscard]] constexpr const char* status_message(StatusCode code) noexcept {
    switch (code) {
    case StatusCode::Ok:
        return "ok";
    case StatusCode::InvalidArgument:
        return "invalid argument";
    case StatusCode::OutOfBounds:
        return "index or offset out of bounds";
    case StatusCode::ReadOnlyBuffer:
        return "target buffer is read-only";
    case StatusCode::UnsupportedDType:
        return "unsupported tensor dtype";
    case StatusCode::InvalidStride:
        return "invalid tensor stride or shape";
    case StatusCode::AlignmentError:
        return "buffer alignment requirement not satisfied";
    case StatusCode::Timeout:
        return "watchdog wall-clock timeout";
    case StatusCode::MemoryLimitExceeded:
        return "watchdog RSS memory cap exceeded";
    case StatusCode::ThermalAbort:
        return "watchdog thermal threshold exceeded";
    case StatusCode::SandboxFault:
        return "hardware exception trapped by sandbox";
    case StatusCode::PluginAbiMismatch:
        return "plugin ABI version mismatch";
    case StatusCode::PluginLoadFailed:
        return "dynamic plugin load failure";
    case StatusCode::CorruptTrace:
        return "corrupt or malformed trace stream";
    case StatusCode::IoError:
        return "I/O error";
    case StatusCode::NotSupported:
        return "operation not supported on current platform";
    case StatusCode::InternalError:
        return "internal error";
    }
    return "unknown status";
}

enum class DType : std::uint8_t {
    Float64 = 0,
    Float32 = 1,
    Float16 = 2,
    BFloat16 = 3,
    Float8E4M3 = 4,
    Float8E5M2 = 5,
    Int32 = 6,
    Int16 = 7,
    Int8 = 8,
    UInt8 = 9,
};

[[nodiscard]] constexpr std::size_t dtype_size_bytes(DType dt) noexcept {
    switch (dt) {
    case DType::Float64:
        return 8U;
    case DType::Float32:
    case DType::Int32:
        return 4U;
    case DType::Float16:
    case DType::BFloat16:
    case DType::Int16:
        return 2U;
    case DType::Float8E4M3:
    case DType::Float8E5M2:
    case DType::Int8:
    case DType::UInt8:
        return 1U;
    }
    return 0U;
}

[[nodiscard]] constexpr bool dtype_is_floating(DType dt) noexcept {
    switch (dt) {
    case DType::Float64:
    case DType::Float32:
    case DType::Float16:
    case DType::BFloat16:
    case DType::Float8E4M3:
    case DType::Float8E5M2:
        return true;
    case DType::Int32:
    case DType::Int16:
    case DType::Int8:
    case DType::UInt8:
        return false;
    }
    return false;
}

// Hierarchical deterministic seed key: guarantees order-independent substream derivation.
struct SeedKey {
    std::uint64_t campaign_seed = 0U;
    std::uint64_t run_id = 0U;
    std::uint32_t worker_id = 0U;
    std::uint32_t op_id = 0U;

    friend constexpr auto operator<=>(const SeedKey&, const SeedKey&) noexcept = default;
};

// Non-owning, zero-copy strided N-D host-memory tensor descriptor.
struct TensorView {
    void* data = nullptr;
    DType dtype = DType::Float32;
    std::uint8_t ndim = 0U;
    bool writable = false;
    std::array<std::int64_t, kMaxTensorDims> shape{};
    std::array<std::int64_t, kMaxTensorDims> byte_strides{};

    [[nodiscard]] constexpr bool is_valid() const noexcept {
        if (data == nullptr || ndim > kMaxTensorDims) {
            return false;
        }
        const std::size_t elem_bytes = dtype_size_bytes(dtype);
        if (elem_bytes == 0U) {
            return false;
        }
        for (std::size_t i = 0U; i < static_cast<std::size_t>(ndim); ++i) {
            if (shape[i] < 0) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] constexpr std::int64_t numel() const noexcept {
        if (!is_valid()) {
            return 0;
        }
        if (ndim == 0U) {
            return 1;
        }
        std::int64_t total = 1;
        for (std::size_t i = 0U; i < static_cast<std::size_t>(ndim); ++i) {
            if (shape[i] == 0) {
                return 0;
            }
            if (total > std::numeric_limits<std::int64_t>::max() / shape[i]) {
                return -1;
            }
            total *= shape[i];
        }
        return total;
    }

    [[nodiscard]] constexpr bool is_c_contiguous() const noexcept {
        if (!is_valid()) {
            return false;
        }
        if (ndim == 0U) {
            return true;
        }
        std::int64_t expected_stride = static_cast<std::int64_t>(dtype_size_bytes(dtype));
        for (std::size_t idx = static_cast<std::size_t>(ndim); idx > 0U; --idx) {
            const std::size_t dim = idx - 1U;
            if (shape[dim] == 0) {
                return true;
            }
            if (shape[dim] > 1 && byte_strides[dim] != expected_stride) {
                return false;
            }
            if (shape[dim] > std::numeric_limits<std::int64_t>::max() / expected_stride) {
                return false;
            }
            expected_stride *= shape[dim];
        }
        return true;
    }
};

struct DurationBounds {
    std::uint64_t wall_timeout_ms = 0U;
    std::uint64_t max_rss_bytes = 0U;
    double max_temp_celsius = 0.0;
};

struct UInt128 {
    std::uint64_t lo = 0U;
    std::uint64_t hi = 0U;

    friend constexpr auto operator<=>(const UInt128&, const UInt128&) noexcept = default;
};

class KSHAR_API SplitMix64 {
public:
    explicit SplitMix64(std::uint64_t seed_val) noexcept : state_(seed_val) {}

    [[nodiscard]] std::uint64_t next_u64() noexcept;
    [[nodiscard]] std::uint64_t state() const noexcept {
        return state_;
    }

private:
    std::uint64_t state_ = 0U;
};

[[nodiscard]] KSHAR_API UInt128 derive_substream_key(const SeedKey& key) noexcept;

class KSHAR_API Pcg64 {
public:
    explicit Pcg64(std::uint64_t seed_val, std::uint64_t stream = 0xDA3E39CB94B95BDBULL) noexcept;
    explicit Pcg64(const SeedKey& key) noexcept;

    void seed(std::uint64_t seed_val, std::uint64_t stream = 0xDA3E39CB94B95BDBULL) noexcept;
    void seed(const SeedKey& key) noexcept;

    [[nodiscard]] std::uint64_t next_u64() noexcept;
    void advance(std::uint64_t delta) noexcept;

    [[nodiscard]] UInt128 state() const noexcept {
        return state_;
    }
    [[nodiscard]] UInt128 increment() const noexcept {
        return inc_;
    }

private:
    UInt128 state_{};
    UInt128 inc_{};
};

class KSHAR_API DeterministicRng {
public:
    explicit DeterministicRng(std::uint64_t seed_val) noexcept;
    explicit DeterministicRng(const SeedKey& key) noexcept;

    void reseed(std::uint64_t seed_val) noexcept;
    void reseed(const SeedKey& key) noexcept;

    [[nodiscard]] std::uint64_t next_u64() noexcept;
    [[nodiscard]] std::uint32_t next_u32() noexcept;
    [[nodiscard]] double next_unit_f64() noexcept;
    [[nodiscard]] float next_unit_f32() noexcept;
    [[nodiscard]] std::uint64_t uniform_index(std::uint64_t bound) noexcept;
    [[nodiscard]] bool bernoulli(double probability) noexcept;
    [[nodiscard]] double normal_f64() noexcept;
    void advance(std::uint64_t delta) noexcept;

    [[nodiscard]] StatusCode sample_unique_indices(std::uint64_t population, std::size_t count,
                                                   std::vector<std::uint64_t>& out) noexcept;

private:
    Pcg64 engine_;
    bool has_spare_ = false;
    double spare_ = 0.0;
};

[[nodiscard]] KSHAR_API const char* core_build_version() noexcept;

static_assert(kCacheLineBytes == KSHAR_CACHELINE_SIZE, "Cache line size mismatch");
static_assert(sizeof(SeedKey) == 24U, "Unexpected SeedKey layout size");
static_assert(sizeof(UInt128) == 16U, "Unexpected UInt128 layout size");
static_assert(std::is_trivially_copyable_v<SeedKey>, "SeedKey must be trivially copyable");
static_assert(std::is_trivially_copyable_v<UInt128>, "UInt128 must be trivially copyable");
static_assert(std::is_trivially_copyable_v<TensorView>, "TensorView must be trivially copyable");

} // namespace kshar
