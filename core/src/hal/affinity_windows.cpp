// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <cstdint>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace kshar::hal {

std::uint32_t hardware_concurrency_clamped() noexcept {
#if defined(_WIN32)
    const DWORD total = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (total > 0U) {
        return static_cast<std::uint32_t>(total);
    }
#endif
    const unsigned int hw = std::thread::hardware_concurrency();
    return hw > 0U ? static_cast<std::uint32_t>(hw) : 1U;
}

StatusCode pin_current_thread_to_core(std::uint32_t core_index) noexcept {
#if defined(_WIN32)
    const WORD group_count = GetActiveProcessorGroupCount();
    std::uint32_t remaining = core_index;

    for (WORD group = 0; group < group_count; ++group) {
        const DWORD count = GetActiveProcessorCount(group);
        if (count == 0U) {
            continue;
        }
        if (remaining < static_cast<std::uint32_t>(count)) {
            if (remaining >= 64U) {
                return StatusCode::OutOfBounds;
            }
            GROUP_AFFINITY ga{};
            ga.Group = group;
            ga.Mask = static_cast<KAFFINITY>(1ULL << remaining);
            if (SetThreadGroupAffinity(GetCurrentThread(), &ga, nullptr) != 0) {
                return StatusCode::Ok;
            }
            return StatusCode::InternalError;
        }
        remaining -= static_cast<std::uint32_t>(count);
    }
    return StatusCode::OutOfBounds;
#else
    (void)core_index;
    return StatusCode::NotSupported;
#endif
}

std::int32_t current_cpu_core() noexcept {
#if defined(_WIN32)
    PROCESSOR_NUMBER proc_num{};
    GetCurrentProcessorNumberEx(&proc_num);
    std::uint32_t base_index = 0U;
    for (WORD group = 0; group < proc_num.Group; ++group) {
        base_index += static_cast<std::uint32_t>(GetActiveProcessorCount(group));
    }
    base_index += static_cast<std::uint32_t>(proc_num.Number);
    return static_cast<std::int32_t>(base_index);
#else
    return -1;
#endif
}

} // namespace kshar::hal
