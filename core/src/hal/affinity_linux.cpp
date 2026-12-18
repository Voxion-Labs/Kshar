// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <thread>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif

namespace kshar::hal {

std::uint32_t hardware_concurrency_clamped() noexcept {
    const unsigned int hw = std::thread::hardware_concurrency();
    if (hw > 0U) {
        return static_cast<std::uint32_t>(hw);
    }
#if defined(__linux__)
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (online > 0) {
        return static_cast<std::uint32_t>(online);
    }
#endif
    return 1U;
}

StatusCode pin_current_thread_to_core(std::uint32_t core_index) noexcept {
#if defined(__linux__)
    const std::uint32_t max_cores = hardware_concurrency_clamped();
    if (core_index >= max_cores || core_index >= static_cast<std::uint32_t>(CPU_SETSIZE)) {
        return StatusCode::OutOfBounds;
    }

    cpu_set_t cpuset{};
    CPU_ZERO(&cpuset);
    CPU_SET(static_cast<std::size_t>(core_index), &cpuset);

    const int rc = pthread_setaffinity_np(pthread_self(), sizeof(cpuset), &cpuset);
    if (rc == 0) {
        return StatusCode::Ok;
    }
    if (rc == EINVAL) {
        return StatusCode::InvalidArgument;
    }
    if (rc == EPERM) {
        return StatusCode::NotSupported;
    }
    return StatusCode::InternalError;
#else
    (void)core_index;
    return StatusCode::NotSupported;
#endif
}

std::int32_t current_cpu_core() noexcept {
#if defined(__linux__)
    const int cpu = sched_getcpu();
    return cpu >= 0 ? static_cast<std::int32_t>(cpu) : -1;
#else
    return -1;
#endif
}

} // namespace kshar::hal
