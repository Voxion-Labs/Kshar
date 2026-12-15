// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_WIN32)
#include <intrin.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach_time.h>
#include <time.h>
#elif defined(__linux__)
#include <time.h>
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(_MSC_VER)
#include <cpuid.h>
#include <x86intrin.h>
#endif

namespace kshar::hal {
namespace {

constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;

[[nodiscard]] std::uint64_t os_monotonic_ns_raw() noexcept {
#if defined(_WIN32)
    LARGE_INTEGER freq{};
    LARGE_INTEGER counter{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) {
        return 0U;
    }
    if (!QueryPerformanceCounter(&counter) || counter.QuadPart < 0) {
        return 0U;
    }
    const auto ticks = static_cast<std::uint64_t>(counter.QuadPart);
    const auto hz = static_cast<std::uint64_t>(freq.QuadPart);
    const std::uint64_t q = ticks / hz;
    const std::uint64_t r = ticks % hz;
    return (q * kNsPerSec) + ((r * kNsPerSec) / hz);
#elif defined(__APPLE__)
    static const mach_timebase_info_data_t kTimebase = []() {
        mach_timebase_info_data_t info{};
        mach_timebase_info(&info);
        return info;
    }();
    const std::uint64_t ticks = mach_continuous_time();
    if (kTimebase.denom == 0U) {
        return 0U;
    }
#if defined(__SIZEOF_INT128__)
    const auto num = static_cast<__uint128_t>(ticks) * static_cast<__uint128_t>(kTimebase.numer);
    const auto scaled = num / static_cast<__uint128_t>(kTimebase.denom);
    return static_cast<std::uint64_t>(scaled);
#else
    const std::uint64_t q = ticks / kTimebase.denom;
    const std::uint64_t r = ticks % kTimebase.denom;
    return (q * kTimebase.numer) + ((r * kTimebase.numer) / kTimebase.denom);
#endif
#elif defined(__linux__)
    struct timespec ts {};
#if defined(CLOCK_MONOTONIC_RAW)
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) == 0) {
        const auto sec_ns = static_cast<std::uint64_t>(ts.tv_sec) * kNsPerSec;
        return sec_ns + static_cast<std::uint64_t>(ts.tv_nsec);
    }
#endif
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        const auto sec_ns = static_cast<std::uint64_t>(ts.tv_sec) * kNsPerSec;
        return sec_ns + static_cast<std::uint64_t>(ts.tv_nsec);
    }
    return 0U;
#else
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    return static_cast<std::uint64_t>(ns);
#endif
}

[[nodiscard]] bool probe_x86_invariant_tsc() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    std::array<int, 4> info{};
    __cpuid(info.data(), static_cast<int>(0x80000000U));
    if (static_cast<std::uint32_t>(info[0]) < 0x80000007U) {
        return false;
    }
    __cpuid(info.data(), static_cast<int>(0x80000007U));
    return (static_cast<std::uint32_t>(info[3]) & (1U << 8U)) != 0U;
#elif defined(__x86_64__)
    unsigned int eax = 0U;
    unsigned int ebx = 0U;
    unsigned int ecx = 0U;
    unsigned int edx = 0U;
    const unsigned int max_ext = __get_cpuid_max(0x80000000U, nullptr);
    if (max_ext < 0x80000007U) {
        return false;
    }
    if (__get_cpuid(0x80000007U, &eax, &ebx, &ecx, &edx) == 0) {
        return false;
    }
    return (edx & (1U << 8U)) != 0U;
#else
    return false;
#endif
}

[[nodiscard]] std::uint64_t read_raw_hw_ticks() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    return static_cast<std::uint64_t>(__rdtsc());
#elif defined(__x86_64__)
    return __rdtsc();
#elif defined(__aarch64__) && !defined(_MSC_VER)
    std::uint64_t cntvct = 0U;
    asm volatile("mrs %0, cntvct_el0" : "=r"(cntvct));
    return cntvct;
#elif defined(_WIN32)
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart > 0 ? static_cast<std::uint64_t>(counter.QuadPart) : 0U;
#else
    return os_monotonic_ns_raw();
#endif
}

[[nodiscard]] std::uint64_t calibrate_ticks_hz_via_os(std::int64_t duration_ns) noexcept {
    const std::uint64_t ns0 = os_monotonic_ns_raw();
    const std::uint64_t t0 = read_raw_hw_ticks();
    std::this_thread::sleep_for(std::chrono::nanoseconds(duration_ns));
    const std::uint64_t t1 = read_raw_hw_ticks();
    const std::uint64_t ns1 = os_monotonic_ns_raw();
    if (ns1 <= ns0 || t1 <= t0) {
        return 0U;
    }
    const std::uint64_t dt = t1 - t0;
    const std::uint64_t dns = ns1 - ns0;
#if defined(__SIZEOF_INT128__)
    const auto num = static_cast<__uint128_t>(dt) * static_cast<__uint128_t>(kNsPerSec);
    const auto hz = num / static_cast<__uint128_t>(dns);
    return static_cast<std::uint64_t>(hz);
#else
    const double ratio = static_cast<double>(dt) / static_cast<double>(dns);
    return static_cast<std::uint64_t>(ratio * static_cast<double>(kNsPerSec));
#endif
}

[[nodiscard]] TimerCalibration compute_calibration() noexcept {
    TimerCalibration cal{};
#if defined(__x86_64__) || defined(_M_X64)
    cal.invariant_tsc = probe_x86_invariant_tsc();
    cal.source = cal.invariant_tsc ? ClockSource::RdtscInvariant : ClockSource::RdtscRaw;
    // Calibrate over 2 ms against the OS monotonic clock.
    const std::uint64_t hz = calibrate_ticks_hz_via_os(2'000'000LL);
    if (hz > 0U) {
        cal.ticks_per_sec = hz;
        cal.ns_per_tick = static_cast<double>(kNsPerSec) / static_cast<double>(hz);
        return cal;
    }
#elif defined(__aarch64__) && !defined(_MSC_VER)
    std::uint64_t cntfrq = 0U;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));
    if (cntfrq > 0U) {
        cal.ticks_per_sec = cntfrq;
        cal.ns_per_tick = static_cast<double>(kNsPerSec) / static_cast<double>(cntfrq);
        cal.source = ClockSource::Arm64Cntvct;
        cal.invariant_tsc = true;
        return cal;
    }
#endif

#if defined(_WIN32)
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        cal.ticks_per_sec = static_cast<std::uint64_t>(freq.QuadPart);
        cal.ns_per_tick = static_cast<double>(kNsPerSec) / static_cast<double>(cal.ticks_per_sec);
        cal.source = ClockSource::WinQpc;
        cal.invariant_tsc = true;
        return cal;
    }
#elif defined(__APPLE__)
    cal.ticks_per_sec = kNsPerSec;
    cal.ns_per_tick = 1.0;
    cal.source = ClockSource::MachAbsolute;
    cal.invariant_tsc = true;
    return cal;
#elif defined(__linux__)
    cal.ticks_per_sec = kNsPerSec;
    cal.ns_per_tick = 1.0;
    cal.source = ClockSource::PosixMonotonic;
    cal.invariant_tsc = true;
    return cal;
#endif
    cal.ticks_per_sec = kNsPerSec;
    cal.ns_per_tick = 1.0;
    return cal;
}

} // namespace

std::uint64_t read_monotonic_ticks() noexcept {
    return read_raw_hw_ticks();
}

std::uint64_t read_serialized_ticks_start() noexcept {
    std::atomic_signal_fence(std::memory_order_seq_cst);
#if defined(_MSC_VER) && defined(_M_X64)
    _mm_lfence();
    const std::uint64_t t = static_cast<std::uint64_t>(__rdtsc());
    _mm_lfence();
    return t;
#elif defined(__x86_64__)
    _mm_lfence();
    const std::uint64_t t = __rdtsc();
    _mm_lfence();
    return t;
#elif defined(__aarch64__) && !defined(_MSC_VER)
    std::uint64_t cntvct = 0U;
    asm volatile("isb\nmrs %0, cntvct_el0" : "=r"(cntvct) : : "memory");
    return cntvct;
#else
    return read_raw_hw_ticks();
#endif
}

std::uint64_t read_serialized_ticks_end() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    unsigned int aux = 0U;
    const std::uint64_t t = static_cast<std::uint64_t>(__rdtscp(&aux));
    _mm_lfence();
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return t;
#elif defined(__x86_64__)
    unsigned int aux = 0U;
    const std::uint64_t t = __rdtscp(&aux);
    _mm_lfence();
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return t;
#elif defined(__aarch64__) && !defined(_MSC_VER)
    std::uint64_t cntvct = 0U;
    asm volatile("isb\nmrs %0, cntvct_el0" : "=r"(cntvct) : : "memory");
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return cntvct;
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return read_raw_hw_ticks();
#endif
}

std::uint64_t monotonic_ns() noexcept {
    return os_monotonic_ns_raw();
}

TimerCalibration timer_calibration() noexcept {
    static const TimerCalibration kCal = compute_calibration();
    return kCal;
}

std::uint64_t ticks_to_ns(std::uint64_t ticks, const TimerCalibration& cal) noexcept {
    if (cal.ticks_per_sec == 0U) {
        return 0U;
    }
#if defined(__SIZEOF_INT128__)
    const auto num = static_cast<__uint128_t>(ticks) * static_cast<__uint128_t>(kNsPerSec);
    const auto ns = num / static_cast<__uint128_t>(cal.ticks_per_sec);
    return static_cast<std::uint64_t>(ns);
#else
    const std::uint64_t q = ticks / cal.ticks_per_sec;
    const std::uint64_t r = ticks % cal.ticks_per_sec;
    return (q * kNsPerSec) + ((r * kNsPerSec) / cal.ticks_per_sec);
#endif
}

const char* clock_source_name(ClockSource source) noexcept {
    switch (source) {
    case ClockSource::Unknown:
        return "unknown";
    case ClockSource::RdtscInvariant:
        return "rdtsc_invariant";
    case ClockSource::RdtscRaw:
        return "rdtsc_raw";
    case ClockSource::Arm64Cntvct:
        return "arm64_cntvct";
    case ClockSource::WinQpc:
        return "win_qpc";
    case ClockSource::MachAbsolute:
        return "mach_absolute";
    case ClockSource::PosixMonotonic:
        return "posix_monotonic";
    }
    return "unknown";
}

} // namespace kshar::hal
