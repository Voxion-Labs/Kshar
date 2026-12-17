// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#if defined(__linux__)
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>

#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace kshar::hal {
namespace {

#if defined(__linux__)
[[nodiscard]] bool read_single_line(const std::filesystem::path& path, std::string& out) noexcept {
    try {
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            return false;
        }
        std::getline(ifs, out);
        while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back())) != 0) {
            out.pop_back();
        }
        return !out.empty();
    } catch (...) {
        return false;
    }
}

[[nodiscard]] bool parse_double_strict(const std::string& text, double& out_val) noexcept {
    try {
        if (text.empty()) {
            return false;
        }
        std::size_t idx = 0U;
        const double val = std::stod(text, &idx);
        if (idx == 0U) {
            return false;
        }
        out_val = val;
        return true;
    } catch (...) {
        return false;
    }
}
#endif

} // namespace

std::uint64_t query_process_rss_bytes() noexcept {
#if defined(__linux__)
    try {
        std::ifstream ifs("/proc/self/statm");
        if (!ifs.is_open()) {
            return 0U;
        }
        std::uint64_t size_pages = 0U;
        std::uint64_t rss_pages = 0U;
        if (!(ifs >> size_pages >> rss_pages)) {
            return 0U;
        }
        const long page_sz = sysconf(_SC_PAGESIZE);
        if (page_sz <= 0) {
            return 0U;
        }
        return rss_pages * static_cast<std::uint64_t>(page_sz);
    } catch (...) {
        return 0U;
    }
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)) != 0) {
        return static_cast<std::uint64_t>(pmc.WorkingSetSize);
    }
    return 0U;
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    const kern_return_t rc = task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                                       reinterpret_cast<task_info_t>(&info), &count);
    if (rc == KERN_SUCCESS) {
        return static_cast<std::uint64_t>(info.resident_size);
    }
    return 0U;
#else
    return 0U;
#endif
}

double query_cpu_temperature_celsius() noexcept {
#if defined(__linux__)
    try {
        const std::filesystem::path thermal_root("/sys/class/thermal");
        std::error_code ec;
        if (!std::filesystem::is_directory(thermal_root, ec)) {
            return -1.0;
        }
        double fallback_temp = -1.0;
        for (const auto& entry : std::filesystem::directory_iterator(thermal_root, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("thermal_zone", 0U) != 0U) {
                continue;
            }
            std::string temp_str;
            if (!read_single_line(entry.path() / "temp", temp_str)) {
                continue;
            }
            double millideg = 0.0;
            if (!parse_double_strict(temp_str, millideg)) {
                continue;
            }
            const double celsius = millideg / 1000.0;
            if (celsius < 0.0 || celsius > 150.0) {
                continue;
            }
            std::string zone_type;
            if (read_single_line(entry.path() / "type", zone_type)) {
                if (zone_type == "x86_pkg_temp" || zone_type == "coretemp" ||
                    zone_type == "k10temp") {
                    return celsius;
                }
            }
            if (fallback_temp < 0.0) {
                fallback_temp = celsius;
            }
        }
        return fallback_temp;
    } catch (...) {
        return -1.0;
    }
#else
    return -1.0;
#endif
}

double query_cpu_frequency_mhz() noexcept {
#if defined(__linux__)
    try {
        std::string khz_str;
        const std::filesystem::path cur_path{
            "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"};
        const std::filesystem::path max_path{
            "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"};
        if (read_single_line(cur_path, khz_str) || read_single_line(max_path, khz_str)) {
            double khz = 0.0;
            if (parse_double_strict(khz_str, khz) && khz > 0.0) {
                return khz / 1000.0;
            }
        }
    } catch (...) {
        return 0.0;
    }
#elif defined(__APPLE__)
    std::uint64_t hz = 0U;
    std::size_t size = sizeof(hz);
    if (sysctlbyname("hw.cpufrequency", &hz, &size, nullptr, 0U) == 0 && hz > 0U) {
        return static_cast<double>(hz) / 1'000'000.0;
    }
#endif
    const TimerCalibration cal = timer_calibration();
    if (cal.source == ClockSource::RdtscInvariant && cal.ticks_per_sec > 0U) {
        return static_cast<double>(cal.ticks_per_sec) / 1'000'000.0;
    }
    return 0.0;
}

SystemTelemetrySnapshot sample_system_sensors() noexcept {
    SystemTelemetrySnapshot snap{};
    snap.process_rss_bytes = query_process_rss_bytes();
    snap.cpu_temp_celsius = query_cpu_temperature_celsius();
    snap.cpu_freq_mhz = query_cpu_frequency_mhz();
    snap.temp_available = snap.cpu_temp_celsius >= 0.0;
    snap.freq_available = snap.cpu_freq_mhz > 0.0;
    return snap;
}

} // namespace kshar::hal
