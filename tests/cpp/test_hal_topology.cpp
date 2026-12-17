// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <thread>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

int test_timers() {
    const kshar::hal::TimerCalibration cal = kshar::hal::timer_calibration();
    KSHAR_CHECK(cal.ticks_per_sec > 0U);
    KSHAR_CHECK(cal.ns_per_tick > 0.0);
    KSHAR_CHECK(cal.source != kshar::hal::ClockSource::Unknown);
    KSHAR_CHECK(!std::string_view(kshar::hal::clock_source_name(cal.source)).empty());

    const std::uint64_t ns0 = kshar::hal::monotonic_ns();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const std::uint64_t ns1 = kshar::hal::monotonic_ns();
    KSHAR_CHECK(ns1 > ns0);

    const std::uint64_t t0 = kshar::hal::read_serialized_ticks_start();
    std::uint64_t acc = 0U;
    for (std::uint64_t i = 0U; i < 1000U; ++i) {
        acc += i;
    }
    const volatile std::uint64_t sink = acc;
    (void)sink;
    const std::uint64_t t1 = kshar::hal::read_serialized_ticks_end();
    KSHAR_CHECK(t1 >= t0);

    const std::uint64_t large_ticks = cal.ticks_per_sec * 100'000ULL;
    const std::uint64_t large_ns = kshar::hal::ticks_to_ns(large_ticks, cal);
    KSHAR_CHECK(large_ns == 100'000ULL * 1'000'000'000ULL);
    return 0;
}

int test_topology() {
    const kshar::hal::TopologyInfo topo = kshar::hal::probe_topology();
    KSHAR_CHECK(topo.logical_cores >= 1U);
    KSHAR_CHECK(topo.physical_cores >= 1U);
    KSHAR_CHECK(topo.physical_cores <= topo.logical_cores);
    KSHAR_CHECK(topo.numa_nodes >= 1U);
    KSHAR_CHECK(topo.page_size_bytes >= 4096U);
    KSHAR_CHECK(topo.cache_line_bytes >= 32U);
    KSHAR_CHECK(topo.total_ram_bytes > 0U);
    KSHAR_CHECK(!topo.os_name.empty());
    KSHAR_CHECK(!topo.arch_name.empty());
    return 0;
}

int test_memory_guard() {
    using kshar::StatusCode;
    using kshar::hal::PageProtection;

    kshar::hal::GuardedBuffer bad_buf{};
    const StatusCode zero_rc = kshar::hal::allocate_guarded_buffer(0U, bad_buf);
    KSHAR_CHECK(zero_rc == StatusCode::InvalidArgument);

    kshar::hal::GuardedBuffer buf{};
    const StatusCode alloc_rc = kshar::hal::allocate_guarded_buffer(1024U, buf);
    KSHAR_CHECK(alloc_rc == StatusCode::Ok);
    KSHAR_CHECK(buf.base != nullptr);
    KSHAR_CHECK(buf.usable_bytes >= 1024U);
    KSHAR_CHECK((buf.usable_bytes % buf.page_size) == 0U);

    std::memset(buf.base, 0x5A, buf.usable_bytes);
    const auto* bytes = static_cast<const std::uint8_t*>(buf.base);
    KSHAR_CHECK(bytes[0] == 0x5AU);
    KSHAR_CHECK(bytes[buf.usable_bytes - 1U] == 0x5AU);

    const StatusCode ro_rc =
        kshar::hal::protect_buffer(buf.base, buf.page_size, PageProtection::ReadOnly);
    KSHAR_CHECK(ro_rc == StatusCode::Ok);
    KSHAR_CHECK(bytes[0] == 0x5AU);

    const StatusCode rw_rc =
        kshar::hal::protect_buffer(buf.base, buf.page_size, PageProtection::ReadWrite);
    KSHAR_CHECK(rw_rc == StatusCode::Ok);

    auto* unaligned = static_cast<std::uint8_t*>(buf.base) + 1U;
    const StatusCode unaligned_rc =
        kshar::hal::protect_buffer(unaligned, buf.page_size, PageProtection::ReadOnly);
    KSHAR_CHECK(unaligned_rc == StatusCode::AlignmentError);

    kshar::hal::free_guarded_buffer(buf);
    KSHAR_CHECK(buf.base == nullptr);
    kshar::hal::free_guarded_buffer(buf);

    void* aligned = kshar::hal::aligned_alloc_bytes(64U, 4096U);
    KSHAR_CHECK(aligned != nullptr);
    KSHAR_CHECK((reinterpret_cast<std::uintptr_t>(aligned) % 64U) == 0U);
    std::memset(aligned, 0x3C, 4096U);
    kshar::hal::aligned_free_bytes(aligned);

    KSHAR_CHECK(kshar::hal::aligned_alloc_bytes(3U, 64U) == nullptr);
    kshar::hal::aligned_free_bytes(nullptr);
    return 0;
}

int test_sensors() {
    const kshar::hal::SystemTelemetrySnapshot snap = kshar::hal::sample_system_sensors();
    KSHAR_CHECK(snap.process_rss_bytes > 0U);
    KSHAR_CHECK(snap.temp_available == (snap.cpu_temp_celsius >= 0.0));
    KSHAR_CHECK(snap.freq_available == (snap.cpu_freq_mhz > 0.0));
    return 0;
}

} // namespace

int main() {
    if (test_timers() != 0) {
        return 1;
    }
    if (test_topology() != 0) {
        return 1;
    }
    if (test_memory_guard() != 0) {
        return 1;
    }
    if (test_sensors() != 0) {
        return 1;
    }
    return 0;
}
