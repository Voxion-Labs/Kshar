// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"

#include <bit>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace kshar::plugins {

namespace {

void set_loader_error(std::string* out_error, std::string_view msg) {
    if (out_error != nullptr) {
        out_error->assign(msg);
    }
}

#if defined(_WIN32)
[[nodiscard]] std::string format_win32_error(DWORD err_code, std::string_view fallback) {
    LPSTR msg_buf = nullptr;
    const DWORD flags =
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = FormatMessageA(flags, nullptr, err_code,
                                     MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                     reinterpret_cast<LPSTR>(&msg_buf), 0U, nullptr);
    if (len == 0U || msg_buf == nullptr) {
        return {fallback.begin(), fallback.end()};
    }
    std::string out(msg_buf, len);
    LocalFree(msg_buf);
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) {
        out.pop_back();
    }
    return out.empty() ? std::string{fallback} : out;
}

[[nodiscard]] bool utf8_to_wide(std::string_view utf8, std::wstring& out_wide) noexcept {
    if (utf8.empty() || utf8.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int src_len = static_cast<int>(utf8.size());
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), src_len,
                                           nullptr, 0);
    if (needed <= 0) {
        return false;
    }
    out_wide.resize(static_cast<std::size_t>(needed));
    const int converted = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), src_len,
                                              out_wide.data(), needed);
    return converted == needed;
}

void win32_unload_handle(void* native_handle) noexcept {
    if (native_handle != nullptr) {
        static_cast<void>(FreeLibrary(static_cast<HMODULE>(native_handle)));
    }
}
#endif

} // namespace

StatusCode load_native_plugin(PluginRegistry& registry, std::string_view library_path,
                              std::string* out_plugin_id, std::string* out_error) {
    if (out_plugin_id != nullptr) {
        out_plugin_id->clear();
    }
    if (out_error != nullptr) {
        out_error->clear();
    }
    if (library_path.empty()) {
        set_loader_error(out_error, "empty native plugin library path");
        return StatusCode::InvalidArgument;
    }

#if defined(_WIN32)
    std::wstring wide_path;
    if (!utf8_to_wide(library_path, wide_path)) {
        set_loader_error(out_error, "invalid UTF-8 native plugin library path");
        return StatusCode::InvalidArgument;
    }

    std::error_code ec;
    if (std::filesystem::is_directory(std::filesystem::path(wide_path), ec)) {
        set_loader_error(out_error, "native plugin path refers to a directory");
        return StatusCode::InvalidArgument;
    }

    HMODULE module_handle = LoadLibraryW(wide_path.c_str());
    if (module_handle == nullptr) {
        const DWORD err = GetLastError();
        if (out_error != nullptr) {
            *out_error = format_win32_error(err, "LoadLibraryW failed");
        }
        return StatusCode::PluginLoadFailed;
    }

    const FARPROC raw_sym = GetProcAddress(module_handle, kPluginEntrySymbol);
    if (raw_sym == nullptr) {
        const DWORD err = GetLastError();
        if (out_error != nullptr) {
            *out_error = format_win32_error(err, "missing kshar_plugin_entry symbol");
        }
        win32_unload_handle(static_cast<void*>(module_handle));
        return StatusCode::PluginLoadFailed;
    }

    static_assert(sizeof(PluginEntryFn) == sizeof(FARPROC),
                  "PluginEntryFn size must match FARPROC size on Windows");
    const auto entry_fn = std::bit_cast<PluginEntryFn>(raw_sym);

    const PluginDescriptor* desc = nullptr;
    try {
        desc = entry_fn();
    } catch (...) {
        win32_unload_handle(static_cast<void*>(module_handle));
        set_loader_error(out_error, "plugin entry function raised an uncaught exception");
        return StatusCode::PluginLoadFailed;
    }

    if (desc == nullptr) {
        win32_unload_handle(static_cast<void*>(module_handle));
        set_loader_error(out_error, "plugin entry returned null descriptor");
        return StatusCode::PluginAbiMismatch;
    }

    const StatusCode reg_rc = registry.register_plugin(
        desc, library_path, static_cast<void*>(module_handle), &win32_unload_handle, out_error);
    if (reg_rc != StatusCode::Ok) {
        win32_unload_handle(static_cast<void*>(module_handle));
        return reg_rc;
    }

    if (out_plugin_id != nullptr && desc->plugin_id != nullptr) {
        out_plugin_id->assign(desc->plugin_id);
    }
    return StatusCode::Ok;
#else
    static_cast<void>(registry);
    set_loader_error(out_error, "Win32 plugin loader unavailable on non-Windows host");
    return StatusCode::NotSupported;
#endif
}

} // namespace kshar::plugins
