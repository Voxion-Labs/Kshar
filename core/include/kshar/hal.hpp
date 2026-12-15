// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace kshar::hal {

enum class ClockSource : std::uint8_t {
    Unknown = 0,
    RdtscInvariant = 1,
    RdtscRaw = 2,
    Arm64Cntvct = 3,
    WinQpc = 4,
    MachAbsolute = 5,
    PosixMonotonic = 6,
};

struct TimerCalibration {
    std::uint64_t ticks_per_sec = 0U;
    double ns_per_tick = 0.0;
    ClockSource source = ClockSource::Unknown;
    bool invariant_tsc = false;
};

struct TopologyInfo {
    std::uint32_t logical_cores = 1U;
    std::uint32_t physical_cores = 1U;
    std::uint32_t numa_nodes = 1U;
    std::uint32_t page_size_bytes = 4096U;
    std::uint32_t cache_line_bytes = 64U;
    std::uint64_t total_ram_bytes = 0U;
    std::uint64_t l1d_bytes = 0U;
    std::uint64_t l2_bytes = 0U;
    std::uint64_t l3_bytes = 0U;
    bool has_avx2 = false;
    bool has_neon = false;
    std::string arch_name;
    std::string os_name;
};

enum class PageProtection : std::uint8_t {
    NoAccess = 0,
    ReadOnly = 1,
    ReadWrite = 2,
};

struct GuardedBuffer {
    void* base = nullptr;
    std::size_t usable_bytes = 0U;
    std::size_t mapped_bytes = 0U;
    std::size_t page_size = 4096U;
    bool has_guard_pages = false;
};

struct SystemTelemetrySnapshot {
    std::uint64_t process_rss_bytes = 0U;
    double cpu_temp_celsius = -1.0;
    double cpu_freq_mhz = 0.0;
    bool temp_available = false;
    bool freq_available = false;
};

[[nodiscard]] KSHAR_API std::uint64_t read_monotonic_ticks() noexcept;
[[nodiscard]] KSHAR_API std::uint64_t read_serialized_ticks_start() noexcept;
[[nodiscard]] KSHAR_API std::uint64_t read_serialized_ticks_end() noexcept;
[[nodiscard]] KSHAR_API std::uint64_t monotonic_ns() noexcept;
[[nodiscard]] KSHAR_API TimerCalibration timer_calibration() noexcept;
[[nodiscard]] KSHAR_API std::uint64_t ticks_to_ns(std::uint64_t ticks,
                                                  const TimerCalibration& cal) noexcept;
[[nodiscard]] KSHAR_API const char* clock_source_name(ClockSource source) noexcept;

[[nodiscard]] KSHAR_API TopologyInfo probe_topology() noexcept;

[[nodiscard]] KSHAR_API StatusCode allocate_guarded_buffer(std::size_t bytes,
                                                           GuardedBuffer& out_buf) noexcept;
KSHAR_API void free_guarded_buffer(GuardedBuffer& buf) noexcept;
[[nodiscard]] KSHAR_API StatusCode protect_buffer(void* ptr, std::size_t bytes,
                                                  PageProtection prot) noexcept;
[[nodiscard]] KSHAR_API void* aligned_alloc_bytes(std::size_t alignment,
                                                  std::size_t bytes) noexcept;
KSHAR_API void aligned_free_bytes(void* ptr) noexcept;

[[nodiscard]] KSHAR_API std::uint64_t query_process_rss_bytes() noexcept;
[[nodiscard]] KSHAR_API double query_cpu_temperature_celsius() noexcept;
[[nodiscard]] KSHAR_API double query_cpu_frequency_mhz() noexcept;
[[nodiscard]] KSHAR_API SystemTelemetrySnapshot sample_system_sensors() noexcept;

[[nodiscard]] KSHAR_API StatusCode pin_current_thread_to_core(std::uint32_t core_index) noexcept;
[[nodiscard]] KSHAR_API std::int32_t current_cpu_core() noexcept;
[[nodiscard]] KSHAR_API std::uint32_t hardware_concurrency_clamped() noexcept;

} // namespace kshar::hal
