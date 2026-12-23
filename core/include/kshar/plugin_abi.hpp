// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#pragma once

#include "kshar/export.h"
#include "kshar/types.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32) || defined(__CYGWIN__)
#define KSHAR_PLUGIN_EXPORT __declspec(dllexport)
#elif (defined(__GNUC__) && (__GNUC__ >= 4)) || defined(__clang__)
#define KSHAR_PLUGIN_EXPORT __attribute__((visibility("default")))
#else
#define KSHAR_PLUGIN_EXPORT
#endif

namespace kshar::plugins {

inline constexpr std::uint32_t kPluginAbiMagic = 0x4B504C47U; // "KPLG"
inline constexpr std::uint32_t kPluginAbiMajor = 1U;
inline constexpr std::uint32_t kPluginAbiMinor = 0U;
inline constexpr const char* kPluginEntrySymbol = "kshar_plugin_entry";
inline constexpr std::size_t kMinPluginIdLength = 3U;
inline constexpr std::size_t kMaxPluginIdLength = 64U;
inline constexpr std::size_t kMaxPluginTextLength = 96U;
inline constexpr std::size_t kPluginSerializedHeaderBytes = 32U;

enum class PluginKind : std::uint8_t {
    FaultModel = 1U,
    StressKernel = 2U,
    MetricObserver = 3U,
};

struct PluginHostContext {
    std::uint32_t host_abi_major = kPluginAbiMajor;
    std::uint32_t host_abi_minor = kPluginAbiMinor;
    std::uint32_t struct_size = static_cast<std::uint32_t>(sizeof(PluginHostContext));
    std::uint32_t reserved = 0U;
    std::uint64_t (*monotonic_ns_fn)() = nullptr;
    std::uint32_t (*crc32c_fn)(const void* data, std::size_t len) = nullptr;
};

struct PluginFaultRequest {
    TensorView tensor{};
    std::uint64_t seed = 0U;
    double intensity = 1.0;
    const char* params_json = nullptr;
    std::uint32_t params_len = 0U;
    std::uint32_t reserved = 0U;
};

struct PluginStressRequest {
    std::uint32_t threads = 1U;
    std::uint32_t reserved = 0U;
    std::uint64_t duration_ms = 50U;
    std::uint64_t max_iterations = 0U;
    std::uint64_t seed = 0U;
    const char* params_json = nullptr;
    std::uint32_t params_len = 0U;
    std::uint32_t reserved2 = 0U;
};

struct PluginExecutionStats {
    std::uint64_t ops_completed = 0U;
    std::uint64_t bytes_touched = 0U;
    std::uint64_t elapsed_ns = 0U;
    std::uint64_t digest = 0U;
    double metric_value = 0.0;
};

using PluginInitFn = StatusCode (*)(const PluginHostContext* host, void** out_state);
using PluginShutdownFn = void (*)(void* state);
using PluginFaultFn = StatusCode (*)(void* state, const PluginFaultRequest* req,
                                     PluginExecutionStats* out_stats);
using PluginStressFn = StatusCode (*)(void* state, const PluginStressRequest* req,
                                      PluginExecutionStats* out_stats);

// C-ABI-compatible native plugin descriptor returned by kshar_plugin_entry().
struct PluginDescriptor {
    std::uint32_t magic = kPluginAbiMagic;
    std::uint32_t struct_size = static_cast<std::uint32_t>(sizeof(PluginDescriptor));
    std::uint32_t abi_major = kPluginAbiMajor;
    std::uint32_t abi_minor = kPluginAbiMinor;
    PluginKind kind = PluginKind::FaultModel;
    std::uint8_t flags = 0U;
    std::uint16_t reserved = 0U;
    std::uint32_t reserved2 = 0U;
    const char* plugin_id = nullptr;
    const char* name = nullptr;
    const char* version = nullptr;
    const char* author = nullptr;
    PluginInitFn init_fn = nullptr;
    PluginShutdownFn shutdown_fn = nullptr;
    PluginFaultFn fault_fn = nullptr;
    PluginStressFn stress_fn = nullptr;
};

using PluginEntryFn = const PluginDescriptor* (*)();
using NativeUnloadFn = void (*)(void* native_handle) noexcept;

struct LoadedPluginRecord {
    std::string plugin_id;
    std::string name;
    std::string version;
    std::string author;
    std::string library_path;
    PluginKind kind = PluginKind::FaultModel;
    const PluginDescriptor* descriptor = nullptr;
    void* native_handle = nullptr;
    void* plugin_state = nullptr;
    NativeUnloadFn unload_fn = nullptr;
};

[[nodiscard]] KSHAR_API bool is_valid_plugin_id(std::string_view plugin_id) noexcept;
[[nodiscard]] KSHAR_API bool is_valid_semver(std::string_view version) noexcept;

[[nodiscard]] KSHAR_API StatusCode validate_plugin_descriptor(const PluginDescriptor* desc,
                                                              std::string* out_error = nullptr);

[[nodiscard]] KSHAR_API StatusCode
validate_plugin_descriptor_bytes(const std::uint8_t* data, std::size_t len,
                                 std::string* out_error = nullptr);

// Thread-safe RAII registry managing validated native/static plugins and shutdown lifecycle.
class KSHAR_API PluginRegistry {
public:
    PluginRegistry() noexcept = default;
    ~PluginRegistry();

    PluginRegistry(const PluginRegistry&) = delete;
    PluginRegistry& operator=(const PluginRegistry&) = delete;
    PluginRegistry(PluginRegistry&&) = delete;
    PluginRegistry& operator=(PluginRegistry&&) = delete;

    [[nodiscard]] StatusCode register_plugin(const PluginDescriptor* desc,
                                             std::string_view library_path = {},
                                             void* native_handle = nullptr,
                                             NativeUnloadFn unload_fn = nullptr,
                                             std::string* out_error = nullptr);

    [[nodiscard]] StatusCode unregister_plugin(std::string_view plugin_id);
    void clear() noexcept;

    [[nodiscard]] bool contains(std::string_view plugin_id) const;
    [[nodiscard]] std::size_t size() const;
    [[nodiscard]] std::vector<LoadedPluginRecord> list_plugins() const;

    [[nodiscard]] StatusCode execute_fault(std::string_view plugin_id,
                                           const PluginFaultRequest& req,
                                           PluginExecutionStats& out_stats) const;
    [[nodiscard]] StatusCode execute_stress(std::string_view plugin_id,
                                            const PluginStressRequest& req,
                                            PluginExecutionStats& out_stats) const;

private:
    mutable std::mutex mutex_;
    std::vector<LoadedPluginRecord> plugins_;
};

// Dynamically load, ABI-validate, initialize, and register a native shared plugin (.so/.dylib/.dll).
[[nodiscard]] KSHAR_API StatusCode load_native_plugin(PluginRegistry& registry,
                                                      std::string_view library_path,
                                                      std::string* out_plugin_id = nullptr,
                                                      std::string* out_error = nullptr);

} // namespace kshar::plugins
