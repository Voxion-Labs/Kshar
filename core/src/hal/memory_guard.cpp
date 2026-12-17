// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

#if defined(__linux__) || defined(__APPLE__)
#include <sys/mman.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace kshar::hal {
namespace {

[[nodiscard]] std::size_t query_os_page_size() noexcept {
#if defined(__linux__) || defined(__APPLE__)
    const long sz = sysconf(_SC_PAGESIZE);
    return sz > 0 ? static_cast<std::size_t>(sz) : 4096U;
#elif defined(_WIN32)
    SYSTEM_INFO sys_info{};
    GetSystemInfo(&sys_info);
    return sys_info.dwPageSize > 0U ? static_cast<std::size_t>(sys_info.dwPageSize) : 4096U;
#else
    return 4096U;
#endif
}

[[nodiscard]] bool round_up_multiple(std::size_t value, std::size_t unit,
                                     std::size_t& out_rounded) noexcept {
    if (unit == 0U || value == 0U) {
        return false;
    }
    const std::size_t rem = value % unit;
    if (rem == 0U) {
        out_rounded = value;
        return true;
    }
    const std::size_t add = unit - rem;
    if (value > std::numeric_limits<std::size_t>::max() - add) {
        return false;
    }
    out_rounded = value + add;
    return true;
}

} // namespace

StatusCode allocate_guarded_buffer(std::size_t bytes, GuardedBuffer& out_buf) noexcept {
    out_buf = GuardedBuffer{};
    if (bytes == 0U) {
        return StatusCode::InvalidArgument;
    }

    const std::size_t page_sz = query_os_page_size();
    std::size_t usable_bytes = 0U;
    if (!round_up_multiple(bytes, page_sz, usable_bytes)) {
        return StatusCode::OutOfBounds;
    }
    const std::size_t guard_overhead = 2U * page_sz;
    if (usable_bytes > std::numeric_limits<std::size_t>::max() - guard_overhead) {
        return StatusCode::OutOfBounds;
    }
    const std::size_t total_bytes = usable_bytes + guard_overhead;

#if defined(__linux__) || defined(__APPLE__)
    void* raw = mmap(nullptr, total_bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) {
        return StatusCode::MemoryLimitExceeded;
    }
    void* usable_ptr = static_cast<std::byte*>(raw) + page_sz;
    if (mprotect(usable_ptr, usable_bytes, PROT_READ | PROT_WRITE) != 0) {
        munmap(raw, total_bytes);
        return StatusCode::InternalError;
    }
    out_buf.base = usable_ptr;
    out_buf.usable_bytes = usable_bytes;
    out_buf.mapped_bytes = total_bytes;
    out_buf.page_size = page_sz;
    out_buf.has_guard_pages = true;
    return StatusCode::Ok;
#elif defined(_WIN32)
    void* raw = VirtualAlloc(nullptr, total_bytes, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    if (raw == nullptr) {
        return StatusCode::MemoryLimitExceeded;
    }
    void* usable_ptr = static_cast<std::byte*>(raw) + page_sz;
    DWORD old_prot = 0U;
    if (VirtualProtect(usable_ptr, usable_bytes, PAGE_READWRITE, &old_prot) == 0) {
        VirtualFree(raw, 0U, MEM_RELEASE);
        return StatusCode::InternalError;
    }
    out_buf.base = usable_ptr;
    out_buf.usable_bytes = usable_bytes;
    out_buf.mapped_bytes = total_bytes;
    out_buf.page_size = page_sz;
    out_buf.has_guard_pages = true;
    return StatusCode::Ok;
#else
    void* ptr = aligned_alloc_bytes(page_sz, usable_bytes);
    if (ptr == nullptr) {
        return StatusCode::MemoryLimitExceeded;
    }
    out_buf.base = ptr;
    out_buf.usable_bytes = usable_bytes;
    out_buf.mapped_bytes = usable_bytes;
    out_buf.page_size = page_sz;
    out_buf.has_guard_pages = false;
    return StatusCode::Ok;
#endif
}

void free_guarded_buffer(GuardedBuffer& buf) noexcept {
    if (buf.base == nullptr || buf.mapped_bytes == 0U) {
        buf = GuardedBuffer{};
        return;
    }
#if defined(__linux__) || defined(__APPLE__)
    void* raw = buf.base;
    if (buf.has_guard_pages) {
        raw = static_cast<std::byte*>(buf.base) - buf.page_size;
    }
    munmap(raw, buf.mapped_bytes);
#elif defined(_WIN32)
    void* raw = buf.base;
    if (buf.has_guard_pages) {
        raw = static_cast<std::byte*>(buf.base) - buf.page_size;
    }
    VirtualFree(raw, 0U, MEM_RELEASE);
#else
    aligned_free_bytes(buf.base);
#endif
    buf = GuardedBuffer{};
}

StatusCode protect_buffer(void* ptr, std::size_t bytes, PageProtection prot) noexcept {
    if (ptr == nullptr || bytes == 0U) {
        return StatusCode::InvalidArgument;
    }
    const std::size_t page_sz = query_os_page_size();
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    if ((addr % page_sz) != 0U) {
        return StatusCode::AlignmentError;
    }

#if defined(__linux__) || defined(__APPLE__)
    int posix_prot = PROT_NONE;
    switch (prot) {
    case PageProtection::NoAccess:
        posix_prot = PROT_NONE;
        break;
    case PageProtection::ReadOnly:
        posix_prot = PROT_READ;
        break;
    case PageProtection::ReadWrite:
        posix_prot = PROT_READ | PROT_WRITE;
        break;
    }
    return mprotect(ptr, bytes, posix_prot) == 0 ? StatusCode::Ok : StatusCode::InternalError;
#elif defined(_WIN32)
    DWORD win_prot = PAGE_NOACCESS;
    switch (prot) {
    case PageProtection::NoAccess:
        win_prot = PAGE_NOACCESS;
        break;
    case PageProtection::ReadOnly:
        win_prot = PAGE_READONLY;
        break;
    case PageProtection::ReadWrite:
        win_prot = PAGE_READWRITE;
        break;
    }
    DWORD old_prot = 0U;
    if (VirtualProtect(ptr, bytes, win_prot, &old_prot) != 0) {
        return StatusCode::Ok;
    }
    return StatusCode::InternalError;
#else
    (void)prot;
    return StatusCode::NotSupported;
#endif
}

void* aligned_alloc_bytes(std::size_t alignment, std::size_t bytes) noexcept {
    if (bytes == 0U || !std::has_single_bit(alignment)) {
        return nullptr;
    }
    const std::size_t eff_align =
        alignment < alignof(std::size_t) ? alignof(std::size_t) : alignment;
    const std::size_t overhead = eff_align - 1U + sizeof(std::size_t);
    if (bytes > std::numeric_limits<std::size_t>::max() - overhead) {
        return nullptr;
    }
    const std::size_t total = bytes + overhead;
    auto* raw = new (std::nothrow) std::byte[total];
    if (raw == nullptr) {
        return nullptr;
    }
    void* cursor = raw + sizeof(std::size_t);
    std::size_t space = total - sizeof(std::size_t);
    void* aligned = std::align(eff_align, bytes, cursor, space);
    if (aligned == nullptr) {
        delete[] raw;
        return nullptr;
    }
    const auto offset = static_cast<std::size_t>(static_cast<std::byte*>(aligned) - raw);
    void* header_slot = static_cast<std::byte*>(aligned) - sizeof(std::size_t);
    std::memcpy(header_slot, &offset, sizeof(offset));
    return aligned;
}

void aligned_free_bytes(void* ptr) noexcept {
    if (ptr == nullptr) {
        return;
    }
    std::size_t offset = 0U;
    const void* header_slot = static_cast<const std::byte*>(ptr) - sizeof(std::size_t);
    std::memcpy(&offset, header_slot, sizeof(offset));
    auto* raw = static_cast<std::byte*>(ptr) - offset;
    delete[] raw;
}

} // namespace kshar::hal
