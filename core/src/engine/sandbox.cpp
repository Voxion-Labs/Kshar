// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/watchdog.hpp"

#include <cstdint>

#if defined(_WIN32)
#include <windows.h>
#else
#include <csetjmp>
#include <csignal>
#include <cstddef>
#include <mutex>
#endif

namespace kshar::engine {

namespace {

#if defined(_WIN32)

int seh_hardware_fault_filter(DWORD code) noexcept {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_FLT_DENORMAL_OPERAND:
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:
    case EXCEPTION_FLT_INEXACT_RESULT:
    case EXCEPTION_FLT_INVALID_OPERATION:
    case EXCEPTION_FLT_OVERFLOW:
    case EXCEPTION_FLT_STACK_CHECK:
    case EXCEPTION_FLT_UNDERFLOW:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_INT_OVERFLOW:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_STACK_OVERFLOW:
        return EXCEPTION_EXECUTE_HANDLER;
    default:
        return EXCEPTION_CONTINUE_SEARCH;
    }
}

bool invoke_seh_trapped(SandboxFn fn, void* user_ctx, StatusCode* out_status, DWORD* out_code) {
    bool trapped = false;
    DWORD code = 0UL;
    StatusCode status = StatusCode::Ok;
    __try {
        status = fn(user_ctx);
    } __except (seh_hardware_fault_filter(code = GetExceptionCode())) {
        trapped = true;
    }
    *out_status = status;
    *out_code = code;
    return trapped;
}

#else

constexpr std::size_t kTrappedSignalCount = 4U;
constexpr int kTrappedSignals[kTrappedSignalCount] = {SIGSEGV, SIGFPE, SIGILL, SIGBUS};

thread_local sigjmp_buf g_jmp_env;
thread_local volatile sig_atomic_t g_jmp_active = 0;
thread_local volatile sig_atomic_t g_caught_signal = 0;

std::mutex g_signal_mutex;
std::size_t g_active_sandboxes = 0U;
volatile sig_atomic_t g_handlers_installed = 0;
struct sigaction g_prev_actions[kTrappedSignalCount]{};

void restore_posix_handlers(std::size_t count) noexcept {
    for (std::size_t i = 0U; i < count; ++i) {
        static_cast<void>(sigaction(kTrappedSignals[i], &g_prev_actions[i], nullptr));
    }
}

void posix_fault_handler(int sig, siginfo_t* info, void* uctx) {
    if (g_jmp_active != 0) {
        g_caught_signal = sig;
        g_jmp_active = 0;
        siglongjmp(g_jmp_env, 1);
    }

    if (g_handlers_installed != 0) {
        for (std::size_t i = 0U; i < kTrappedSignalCount; ++i) {
            if (kTrappedSignals[i] == sig) {
                const struct sigaction& prev = g_prev_actions[i];
                if ((prev.sa_flags & SA_SIGINFO) != 0 && prev.sa_sigaction != nullptr) {
                    prev.sa_sigaction(sig, info, uctx);
                    return;
                }
                if (prev.sa_handler != nullptr && prev.sa_handler != SIG_DFL &&
                    prev.sa_handler != SIG_IGN) {
                    prev.sa_handler(sig);
                    return;
                }
                break;
            }
        }
    }

    struct sigaction dfl {};
    dfl.sa_handler = SIG_DFL;
    static_cast<void>(sigemptyset(&dfl.sa_mask));
    static_cast<void>(sigaction(sig, &dfl, nullptr));
}

class PosixSignalGuard {
public:
    PosixSignalGuard() {
        std::lock_guard<std::mutex> lock(g_signal_mutex);
        if (g_active_sandboxes == 0U) {
            struct sigaction sa {};
            sa.sa_sigaction = &posix_fault_handler;
            static_cast<void>(sigemptyset(&sa.sa_mask));
            sa.sa_flags = SA_SIGINFO | SA_NODEFER;

            for (std::size_t i = 0U; i < kTrappedSignalCount; ++i) {
                if (sigaction(kTrappedSignals[i], &sa, &g_prev_actions[i]) != 0) {
                    restore_posix_handlers(i);
                    return;
                }
            }
            g_handlers_installed = 1;
        }
        ++g_active_sandboxes;
        acquired_ = true;
    }

    ~PosixSignalGuard() {
        if (!acquired_) {
            return;
        }
        try {
            std::lock_guard<std::mutex> lock(g_signal_mutex);
            if (g_active_sandboxes > 0U) {
                --g_active_sandboxes;
                if (g_active_sandboxes == 0U && g_handlers_installed != 0) {
                    g_handlers_installed = 0;
                    restore_posix_handlers(kTrappedSignalCount);
                }
            }
        } catch (...) {
            g_handlers_installed = 0;
        }
    }

    PosixSignalGuard(const PosixSignalGuard&) = delete;
    PosixSignalGuard& operator=(const PosixSignalGuard&) = delete;
    PosixSignalGuard(PosixSignalGuard&&) = delete;
    PosixSignalGuard& operator=(PosixSignalGuard&&) = delete;

    [[nodiscard]] bool ok() const noexcept {
        return acquired_;
    }

private:
    bool acquired_ = false;
};

bool invoke_posix_trapped(SandboxFn fn, void* user_ctx, StatusCode* out_status) {
    g_caught_signal = 0;
    g_jmp_active = 1;
    if (sigsetjmp(g_jmp_env, 1) == 0) {
        *out_status = fn(user_ctx);
        g_jmp_active = 0;
        return false;
    }
    g_jmp_active = 0;
    return true;
}

#endif

} // namespace

SandboxResult execute_sandboxed(SandboxFn fn, void* user_ctx) {
    SandboxResult result{};
    if (fn == nullptr) {
        result.status = StatusCode::InvalidArgument;
        return result;
    }

#if defined(_WIN32)
    StatusCode call_status = StatusCode::Ok;
    DWORD exc_code = 0UL;
    if (invoke_seh_trapped(fn, user_ctx, &call_status, &exc_code)) {
        result.status = StatusCode::SandboxFault;
        result.seh_exception_code = static_cast<std::uint32_t>(exc_code);
        result.fault_trapped = true;
    } else {
        result.status = call_status;
    }
#else
    PosixSignalGuard guard;
    if (!guard.ok()) {
        result.status = StatusCode::InternalError;
        return result;
    }

    StatusCode call_status = StatusCode::Ok;
    if (invoke_posix_trapped(fn, user_ctx, &call_status)) {
        result.status = StatusCode::SandboxFault;
        result.native_signal = static_cast<std::int32_t>(g_caught_signal);
        result.fault_trapped = true;
    } else {
        result.status = call_status;
    }
#endif

    return result;
}

} // namespace kshar::engine
