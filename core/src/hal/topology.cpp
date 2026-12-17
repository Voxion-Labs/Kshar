// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <unistd.h>
#elif defined(_WIN32)
#include <intrin.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <unistd.h>
#endif

#if defined(__x86_64__) && !defined(_MSC_VER)
#include <cpuid.h>
#endif

namespace kshar::hal {
namespace {

[[nodiscard]] const char* detect_os_name() noexcept {
#if defined(__linux__)
    return "linux";
#elif defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "unknown";
#endif
}

[[nodiscard]] const char* detect_arch_name() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#else
    return "unknown";
#endif
}

#if defined(__x86_64__) || defined(_M_X64)
[[nodiscard]] std::uint64_t read_xcr0() noexcept {
#if defined(_MSC_VER)
    return _xgetbv(0U);
#else
    std::uint32_t eax = 0U;
    std::uint32_t edx = 0U;
    asm volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0U));
    return (static_cast<std::uint64_t>(edx) << 32U) | static_cast<std::uint64_t>(eax);
#endif
}

[[nodiscard]] bool probe_x86_avx2() noexcept {
#if defined(_MSC_VER)
    std::array<int, 4> regs{};
    __cpuid(regs.data(), 0);
    if (regs[0] < 7) {
        return false;
    }
    __cpuid(regs.data(), 1);
    const auto ecx1 = static_cast<std::uint32_t>(regs[2]);
    const bool has_osxsave = (ecx1 & (1U << 27U)) != 0U;
    const bool has_avx = (ecx1 & (1U << 28U)) != 0U;
    if (!has_osxsave || !has_avx) {
        return false;
    }
    if ((read_xcr0() & 0x6ULL) != 0x6ULL) {
        return false;
    }
    __cpuidex(regs.data(), 7, 0);
    return (static_cast<std::uint32_t>(regs[1]) & (1U << 5U)) != 0U;
#else
    unsigned int eax = 0U;
    unsigned int ebx = 0U;
    unsigned int ecx = 0U;
    unsigned int edx = 0U;
    if (__get_cpuid_max(0U, nullptr) < 7U) {
        return false;
    }
    if (__get_cpuid(1U, &eax, &ebx, &ecx, &edx) == 0) {
        return false;
    }
    const bool has_osxsave = (ecx & (1U << 27U)) != 0U;
    const bool has_avx = (ecx & (1U << 28U)) != 0U;
    if (!has_osxsave || !has_avx) {
        return false;
    }
    if ((read_xcr0() & 0x6ULL) != 0x6ULL) {
        return false;
    }
    if (__get_cpuid_count(7U, 0U, &eax, &ebx, &ecx, &edx) == 0) {
        return false;
    }
    return (ebx & (1U << 5U)) != 0U;
#endif
}
#endif

#if defined(__linux__)
[[nodiscard]] bool read_sysfs_string(const std::filesystem::path& path, std::string& out) noexcept {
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

[[nodiscard]] std::uint64_t parse_size_with_suffix(const std::string& text) noexcept {
    if (text.empty()) {
        return 0U;
    }
    std::uint64_t value = 0U;
    std::size_t idx = 0U;
    while (idx < text.size() && std::isdigit(static_cast<unsigned char>(text[idx])) != 0) {
        value = (value * 10U) + static_cast<std::uint64_t>(text[idx] - '0');
        ++idx;
    }
    if (idx < text.size()) {
        const char unit = static_cast<char>(std::toupper(static_cast<unsigned char>(text[idx])));
        if (unit == 'K') {
            value *= 1024ULL;
        } else if (unit == 'M') {
            value *= 1024ULL * 1024ULL;
        } else if (unit == 'G') {
            value *= 1024ULL * 1024ULL * 1024ULL;
        }
    }
    return value;
}

void probe_linux_topology(TopologyInfo& info) noexcept {
    try {
        const long page_sz = sysconf(_SC_PAGESIZE);
        if (page_sz > 0) {
            info.page_size_bytes = static_cast<std::uint32_t>(page_sz);
        }
        const long phys_pages = sysconf(_SC_PHYS_PAGES);
        if (phys_pages > 0 && page_sz > 0) {
            info.total_ram_bytes =
                static_cast<std::uint64_t>(phys_pages) * static_cast<std::uint64_t>(page_sz);
        }

        const std::filesystem::path cache_root("/sys/devices/system/cpu/cpu0/cache");
        std::error_code ec;
        if (std::filesystem::is_directory(cache_root, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(cache_root, ec)) {
                if (!entry.is_directory(ec)) {
                    continue;
                }
                std::string level_str;
                std::string type_str;
                std::string size_str;
                if (!read_sysfs_string(entry.path() / "level", level_str) ||
                    !read_sysfs_string(entry.path() / "type", type_str) ||
                    !read_sysfs_string(entry.path() / "size", size_str)) {
                    continue;
                }
                const std::uint64_t level = parse_size_with_suffix(level_str);
                const std::uint64_t bytes = parse_size_with_suffix(size_str);
                if (level == 1U && (type_str == "Data" || type_str == "Unified")) {
                    info.l1d_bytes = bytes;
                    std::string line_str;
                    if (read_sysfs_string(entry.path() / "coherency_line_size", line_str)) {
                        const std::uint64_t line_sz = parse_size_with_suffix(line_str);
                        if (line_sz > 0U) {
                            info.cache_line_bytes = static_cast<std::uint32_t>(line_sz);
                        }
                    }
                } else if (level == 2U && info.l2_bytes == 0U) {
                    info.l2_bytes = bytes;
                } else if (level == 3U && info.l3_bytes == 0U) {
                    info.l3_bytes = bytes;
                }
            }
        }

        const std::filesystem::path cpu_root("/sys/devices/system/cpu");
        std::vector<std::pair<std::uint64_t, std::uint64_t>> core_pairs;
        if (std::filesystem::is_directory(cpu_root, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(cpu_root, ec)) {
                const std::string name = entry.path().filename().string();
                if (name.rfind("cpu", 0U) != 0U || name.size() <= 3U ||
                    std::isdigit(static_cast<unsigned char>(name[3])) == 0) {
                    continue;
                }
                std::string pkg_str;
                std::string cid_str;
                if (read_sysfs_string(entry.path() / "topology/physical_package_id", pkg_str) &&
                    read_sysfs_string(entry.path() / "topology/core_id", cid_str)) {
                    const std::uint64_t pkg_id = parse_size_with_suffix(pkg_str);
                    const std::uint64_t cid = parse_size_with_suffix(cid_str);
                    core_pairs.emplace_back(pkg_id, cid);
                }
            }
        }
        if (!core_pairs.empty()) {
            std::sort(core_pairs.begin(), core_pairs.end());
            core_pairs.erase(std::unique(core_pairs.begin(), core_pairs.end()), core_pairs.end());
            info.physical_cores = static_cast<std::uint32_t>(core_pairs.size());
        }

        const std::filesystem::path node_root("/sys/devices/system/node");
        std::uint32_t node_count = 0U;
        if (std::filesystem::is_directory(node_root, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(node_root, ec)) {
                const std::string name = entry.path().filename().string();
                if (name.rfind("node", 0U) == 0U && name.size() > 4U &&
                    std::isdigit(static_cast<unsigned char>(name[4])) != 0) {
                    ++node_count;
                }
            }
        }
        if (node_count > 0U) {
            info.numa_nodes = node_count;
        }
    } catch (...) {
        info.logical_cores = std::max(info.logical_cores, std::uint32_t{1U});
    }
}
#elif defined(_WIN32)
void probe_windows_topology(TopologyInfo& info) noexcept {
    try {
        SYSTEM_INFO sys_info{};
        GetSystemInfo(&sys_info);
        if (sys_info.dwPageSize > 0U) {
            info.page_size_bytes = static_cast<std::uint32_t>(sys_info.dwPageSize);
        }

        MEMORYSTATUSEX mem_status{};
        mem_status.dwLength = sizeof(mem_status);
        if (GlobalMemoryStatusEx(&mem_status) != 0) {
            info.total_ram_bytes = static_cast<std::uint64_t>(mem_status.ullTotalPhys);
        }

        DWORD len = 0U;
        GetLogicalProcessorInformationEx(RelationAll, nullptr, &len);
        if (len == 0U || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            return;
        }

        using WinProcInfoEx = SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;
        std::vector<std::byte> buf(len);
        auto* base = reinterpret_cast<WinProcInfoEx*>(buf.data());
        if (GetLogicalProcessorInformationEx(RelationAll, base, &len) == 0) {
            return;
        }

        std::uint32_t phys_cores = 0U;
        std::uint32_t log_cores = 0U;
        std::uint32_t numa_count = 0U;
        std::size_t offset = 0U;

        while (offset < static_cast<std::size_t>(len)) {
            const auto* rec = reinterpret_cast<const WinProcInfoEx*>(buf.data() + offset);
            if (rec->Size == 0U) {
                break;
            }
            if (rec->Relationship == RelationProcessorCore) {
                ++phys_cores;
                for (WORD g = 0; g < rec->Processor.GroupCount; ++g) {
                    const auto mask = static_cast<std::uintptr_t>(rec->Processor.GroupMask[g].Mask);
                    log_cores += static_cast<std::uint32_t>(std::popcount(mask));
                }
            } else if (rec->Relationship == RelationNumaNode) {
                ++numa_count;
            } else if (rec->Relationship == RelationCache) {
                const auto& cache = rec->Cache;
                if (cache.Level == 1 && (cache.Type == CacheData || cache.Type == CacheUnified)) {
                    info.l1d_bytes = static_cast<std::uint64_t>(cache.CacheSize);
                    if (cache.LineSize > 0U) {
                        info.cache_line_bytes = static_cast<std::uint32_t>(cache.LineSize);
                    }
                } else if (cache.Level == 2 && info.l2_bytes == 0U) {
                    info.l2_bytes = static_cast<std::uint64_t>(cache.CacheSize);
                } else if (cache.Level == 3 && info.l3_bytes == 0U) {
                    info.l3_bytes = static_cast<std::uint64_t>(cache.CacheSize);
                }
            }
            offset += static_cast<std::size_t>(rec->Size);
        }

        if (phys_cores > 0U) {
            info.physical_cores = phys_cores;
        }
        if (log_cores > 0U) {
            info.logical_cores = log_cores;
        }
        if (numa_count > 0U) {
            info.numa_nodes = numa_count;
        }
    } catch (...) {
        info.logical_cores = std::max(info.logical_cores, std::uint32_t{1U});
    }
}
#elif defined(__APPLE__)
template <typename T>
[[nodiscard]] bool read_sysctl(const char* name, T& out) noexcept {
    std::size_t size = sizeof(T);
    return sysctlbyname(name, &out, &size, nullptr, 0U) == 0 && size == sizeof(T);
}

void probe_macos_topology(TopologyInfo& info) noexcept {
    const long page_sz = sysconf(_SC_PAGESIZE);
    if (page_sz > 0) {
        info.page_size_bytes = static_cast<std::uint32_t>(page_sz);
    }
    std::uint32_t val32 = 0U;
    std::uint64_t val64 = 0U;
    if (read_sysctl("hw.logicalcpu", val32) && val32 > 0U) {
        info.logical_cores = val32;
    }
    if (read_sysctl("hw.physicalcpu", val32) && val32 > 0U) {
        info.physical_cores = val32;
    }
    if (read_sysctl("hw.memsize", val64)) {
        info.total_ram_bytes = val64;
    }
    if (read_sysctl("hw.cachelinesize", val64) && val64 > 0U) {
        info.cache_line_bytes = static_cast<std::uint32_t>(val64);
    }
    if (read_sysctl("hw.l1dcachesize", val64)) {
        info.l1d_bytes = val64;
    }
    if (read_sysctl("hw.l2cachesize", val64)) {
        info.l2_bytes = val64;
    }
    if (read_sysctl("hw.l3cachesize", val64)) {
        info.l3_bytes = val64;
    }
}
#endif

} // namespace

TopologyInfo probe_topology() noexcept {
    TopologyInfo info{};
    try {
        info.os_name = detect_os_name();
        info.arch_name = detect_arch_name();

        const unsigned int hw = std::thread::hardware_concurrency();
        if (hw > 0U) {
            info.logical_cores = hw;
            info.physical_cores = hw;
        }

#if defined(__x86_64__) || defined(_M_X64)
        info.has_avx2 = probe_x86_avx2();
#elif defined(__aarch64__) || defined(_M_ARM64)
        info.has_neon = true;
#endif

#if defined(__linux__)
        probe_linux_topology(info);
#elif defined(_WIN32)
        probe_windows_topology(info);
#elif defined(__APPLE__)
        probe_macos_topology(info);
#endif

        if (info.physical_cores > info.logical_cores) {
            info.physical_cores = info.logical_cores;
        }
    } catch (...) {
        info.logical_cores = std::max(info.logical_cores, std::uint32_t{1U});
    }
    return info;
}

} // namespace kshar::hal
