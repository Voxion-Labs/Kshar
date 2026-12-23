// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"

#include <bit>
#include <cstddef>
#include <dlfcn.h>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

namespace kshar::plugins {

namespace {

std::mutex& dl_loader_mutex() noexcept {
    static std::mutex mu;
    return mu;
}

[[nodiscard]] std::string read_dl_error(std::string_view fallback) {
    const char* raw_err = dlerror(); // NOLINT(concurrency-mt-unsafe)
    if (raw_err != nullptr && *raw_err != '\0') {
        return raw_err;
    }
    return {fallback.begin(), fallback.end()};
}

void set_loader_error(std::string* out_error, std::string_view msg) {
    if (out_error != nullptr) {
        out_error->assign(msg);
    }
}

void posix_unload_handle(void* native_handle) noexcept {
    if (native_handle != nullptr) {
        std::lock_guard<std::mutex> lock(dl_loader_mutex());
        static_cast<void>(dlclose(native_handle));
    }
}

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

    const std::string path_str(library_path);
    std::error_code ec;
    if (std::filesystem::is_directory(path_str, ec)) {
        set_loader_error(out_error, "native plugin path refers to a directory");
        return StatusCode::InvalidArgument;
    }

    void* handle = nullptr;
    void* raw_sym = nullptr;
    {
        std::lock_guard<std::mutex> lock(dl_loader_mutex());
        static_cast<void>(dlerror()); // NOLINT(concurrency-mt-unsafe)
        handle = dlopen(path_str.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            if (out_error != nullptr) {
                *out_error = read_dl_error("dlopen failed");
            }
            return StatusCode::PluginLoadFailed;
        }

        static_cast<void>(dlerror()); // NOLINT(concurrency-mt-unsafe)
        raw_sym = dlsym(handle, kPluginEntrySymbol);
        const char* sym_err = dlerror(); // NOLINT(concurrency-mt-unsafe)
        if (sym_err != nullptr || raw_sym == nullptr) {
            if (out_error != nullptr) {
                *out_error = (sym_err != nullptr && *sym_err != '\0')
                                 ? sym_err
                                 : "missing kshar_plugin_entry symbol";
            }
            static_cast<void>(dlclose(handle));
            return StatusCode::PluginLoadFailed;
        }
    }

    static_assert(sizeof(PluginEntryFn) == sizeof(void*),
                  "Function pointer size must match object pointer size on POSIX");
    const auto entry_fn = std::bit_cast<PluginEntryFn>(raw_sym);

    const PluginDescriptor* desc = nullptr;
    try {
        desc = entry_fn();
    } catch (...) {
        posix_unload_handle(handle);
        set_loader_error(out_error, "plugin entry function raised an uncaught exception");
        return StatusCode::PluginLoadFailed;
    }

    if (desc == nullptr) {
        posix_unload_handle(handle);
        set_loader_error(out_error, "plugin entry returned null descriptor");
        return StatusCode::PluginAbiMismatch;
    }

    const StatusCode reg_rc =
        registry.register_plugin(desc, library_path, handle, &posix_unload_handle, out_error);
    if (reg_rc != StatusCode::Ok) {
        posix_unload_handle(handle);
        return reg_rc;
    }

    if (out_plugin_id != nullptr && desc->plugin_id != nullptr) {
        out_plugin_id->assign(desc->plugin_id);
    }
    return StatusCode::Ok;
}

} // namespace kshar::plugins
