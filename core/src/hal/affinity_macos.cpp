// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <cstdint>
#include <thread>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_act.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <sys/sysctl.h>
#endif

namespace kshar::hal {

std::uint32_t hardware_concurrency_clamped() noexcept {
#if defined(__APPLE__)
    std::uint32_t logical = 0U;
    std::size_t size = sizeof(logical);
    if (sysctlbyname("hw.logicalcpu", &logical, &size, nullptr, 0U) == 0 && logical > 0U) {
        return logical;
    }
#endif
    const unsigned int hw = std::thread::hardware_concurrency();
    return hw > 0U ? static_cast<std::uint32_t>(hw) : 1U;
}

StatusCode pin_current_thread_to_core(std::uint32_t core_index) noexcept {
#if defined(__APPLE__)
    const std::uint32_t max_cores = hardware_concurrency_clamped();
    if (core_index >= max_cores) {
        return StatusCode::OutOfBounds;
    }

    // XNU uses 1-based non-zero affinity tags (tag 0 clears affinity).
    thread_affinity_policy_data_t policy{static_cast<integer_t>(core_index + 1U)};
    const mach_port_t mach_thread = pthread_mach_thread_np(pthread_self());
    constexpr auto kPolicyCount =
        static_cast<mach_msg_type_number_t>(sizeof(policy) / sizeof(integer_t));
    auto* policy_ptr = reinterpret_cast<thread_policy_t>(&policy);
    const kern_return_t rc =
        thread_policy_set(mach_thread, THREAD_AFFINITY_POLICY, policy_ptr, kPolicyCount);
    if (rc == KERN_SUCCESS) {
        return StatusCode::Ok;
    }
    if (rc == KERN_NOT_SUPPORTED) {
        return StatusCode::NotSupported;
    }
    return StatusCode::InternalError;
#else
    (void)core_index;
    return StatusCode::NotSupported;
#endif
}

std::int32_t current_cpu_core() noexcept {
    return -1;
}

} // namespace kshar::hal
