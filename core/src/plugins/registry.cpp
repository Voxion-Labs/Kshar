// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/plugin_abi.hpp"
#include "kshar/telemetry.hpp"

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kshar::plugins {

namespace {

[[nodiscard]] std::uint64_t host_monotonic_ns() {
    return hal::monotonic_ns();
}

[[nodiscard]] std::uint32_t host_crc32c(const void* data, std::size_t len) {
    return telemetry::crc32c(data, len);
}

[[nodiscard]] PluginHostContext make_host_context() noexcept {
    return PluginHostContext{
        .host_abi_major = kPluginAbiMajor,
        .host_abi_minor = kPluginAbiMinor,
        .struct_size = static_cast<std::uint32_t>(sizeof(PluginHostContext)),
        .reserved = 0U,
        .monotonic_ns_fn = &host_monotonic_ns,
        .crc32c_fn = &host_crc32c,
    };
}

void release_record_resources(LoadedPluginRecord& rec) noexcept {
    if (rec.descriptor != nullptr && rec.descriptor->shutdown_fn != nullptr) {
        try {
            rec.descriptor->shutdown_fn(rec.plugin_state);
        } catch (...) {
            rec.plugin_state = nullptr;
        }
        rec.plugin_state = nullptr;
    }
    if (rec.unload_fn != nullptr && rec.native_handle != nullptr) {
        rec.unload_fn(rec.native_handle);
        rec.native_handle = nullptr;
    }
}

} // namespace

PluginRegistry::~PluginRegistry() {
    clear();
}

StatusCode PluginRegistry::register_plugin(const PluginDescriptor* desc,
                                           std::string_view library_path, void* native_handle,
                                           NativeUnloadFn unload_fn, std::string* out_error) {
    const StatusCode val_rc = validate_plugin_descriptor(desc, out_error);
    if (val_rc != StatusCode::Ok) {
        return val_rc;
    }

    const std::string_view plugin_id(desc->plugin_id);
    std::lock_guard<std::mutex> lock(mutex_);

    for (const LoadedPluginRecord& existing : plugins_) {
        if (existing.plugin_id == plugin_id) {
            if (out_error != nullptr) {
                *out_error = "duplicate plugin_id registered: " + existing.plugin_id;
            }
            return StatusCode::InvalidArgument;
        }
    }

    void* state = nullptr;
    if (desc->init_fn != nullptr) {
        const PluginHostContext host_ctx = make_host_context();
        try {
            const StatusCode init_rc = desc->init_fn(&host_ctx, &state);
            if (init_rc != StatusCode::Ok) {
                if (out_error != nullptr) {
                    *out_error = "plugin init_fn returned failure status";
                }
                return init_rc;
            }
        } catch (...) {
            if (out_error != nullptr) {
                *out_error = "plugin init_fn raised an uncaught exception";
            }
            return StatusCode::PluginLoadFailed;
        }
    }

    LoadedPluginRecord rec{};
    rec.plugin_id = std::string(plugin_id);
    rec.name = desc->name;
    rec.version = desc->version;
    rec.author = desc->author;
    rec.library_path = std::string(library_path);
    rec.kind = desc->kind;
    rec.descriptor = desc;
    rec.native_handle = native_handle;
    rec.plugin_state = state;
    rec.unload_fn = unload_fn;

    plugins_.push_back(std::move(rec));
    return StatusCode::Ok;
}

StatusCode PluginRegistry::unregister_plugin(std::string_view plugin_id) {
    if (plugin_id.empty()) {
        return StatusCode::InvalidArgument;
    }

    LoadedPluginRecord removed{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it =
            std::find_if(plugins_.begin(), plugins_.end(), [&](const LoadedPluginRecord& rec) {
                return rec.plugin_id == plugin_id;
            });
        if (it == plugins_.end()) {
            return StatusCode::OutOfBounds;
        }
        removed = std::move(*it);
        plugins_.erase(it);
        found = true;
    }

    if (found) {
        release_record_resources(removed);
    }
    return StatusCode::Ok;
}

void PluginRegistry::clear() noexcept {
    std::vector<LoadedPluginRecord> drained;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        drained.swap(plugins_);
    }

    for (auto& record : std::ranges::reverse_view(drained)) {
        release_record_resources(record);
    }
}

bool PluginRegistry::contains(std::string_view plugin_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::any_of(plugins_.begin(), plugins_.end(), [&](const LoadedPluginRecord& rec) {
        return rec.plugin_id == plugin_id;
    });
}

std::size_t PluginRegistry::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return plugins_.size();
}

std::vector<LoadedPluginRecord> PluginRegistry::list_plugins() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return plugins_;
}

StatusCode PluginRegistry::execute_fault(std::string_view plugin_id,
                                         const PluginFaultRequest& req,
                                         PluginExecutionStats& out_stats) const {
    out_stats = PluginExecutionStats{};
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it =
        std::find_if(plugins_.begin(), plugins_.end(), [&](const LoadedPluginRecord& rec) {
            return rec.plugin_id == plugin_id;
        });
    if (it == plugins_.end()) {
        return StatusCode::OutOfBounds;
    }
    if (it->descriptor == nullptr || it->descriptor->fault_fn == nullptr) {
        return StatusCode::NotSupported;
    }

    try {
        return it->descriptor->fault_fn(it->plugin_state, &req, &out_stats);
    } catch (...) {
        return StatusCode::InternalError;
    }
}

StatusCode PluginRegistry::execute_stress(std::string_view plugin_id,
                                          const PluginStressRequest& req,
                                          PluginExecutionStats& out_stats) const {
    out_stats = PluginExecutionStats{};
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it =
        std::find_if(plugins_.begin(), plugins_.end(), [&](const LoadedPluginRecord& rec) {
            return rec.plugin_id == plugin_id;
        });
    if (it == plugins_.end()) {
        return StatusCode::OutOfBounds;
    }
    if (it->descriptor == nullptr || it->descriptor->stress_fn == nullptr) {
        return StatusCode::NotSupported;
    }

    try {
        return it->descriptor->stress_fn(it->plugin_state, &req, &out_stats);
    } catch (...) {
        return StatusCode::InternalError;
    }
}

} // namespace kshar::plugins
