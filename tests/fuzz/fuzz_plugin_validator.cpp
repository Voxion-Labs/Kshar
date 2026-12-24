// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace {

kshar::StatusCode stub_init(const kshar::plugins::PluginHostContext* /*host*/,
                            void** /*out_state*/) {
    return kshar::StatusCode::Ok;
}

void stub_shutdown(void* /*state*/) {}

kshar::StatusCode stub_fault(void* /*state*/, const kshar::plugins::PluginFaultRequest* /*req*/,
                             kshar::plugins::PluginExecutionStats* /*out_stats*/) {
    return kshar::StatusCode::Ok;
}

kshar::StatusCode stub_stress(void* /*state*/, const kshar::plugins::PluginStressRequest* /*req*/,
                              kshar::plugins::PluginExecutionStats* /*out_stats*/) {
    return kshar::StatusCode::Ok;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using kshar::StatusCode;
    using kshar::plugins::PluginDescriptor;
    using kshar::plugins::PluginKind;
    using kshar::plugins::PluginRegistry;

    std::string err;
    static_cast<void>(kshar::plugins::validate_plugin_descriptor_bytes(data, size, &err));

    if (data == nullptr || size == 0U) {
        return 0;
    }

    const std::string_view raw_sv(reinterpret_cast<const char*>(data), size);
    const std::size_t split = std::min<std::size_t>(size, static_cast<std::size_t>(data[0] & 63U));
    static_cast<void>(kshar::plugins::is_valid_plugin_id(raw_sv.substr(0U, split)));
    static_cast<void>(kshar::plugins::is_valid_semver(raw_sv.substr(split)));

    if (size >= 8U) {
        const std::size_t str_len = std::min<std::size_t>(size - 4U, 128U);
        const std::string bounded(reinterpret_cast<const char*>(data + 4U), str_len);

        PluginDescriptor desc{};
        desc.abi_major = static_cast<std::uint32_t>(data[0] & 3U);
        desc.abi_minor = static_cast<std::uint32_t>(data[1] & 3U);
        desc.kind = static_cast<PluginKind>((data[2] % 4U) + 1U);
        desc.flags = static_cast<std::uint8_t>(data[3] & 0x01U);
        desc.plugin_id = ((data[3] & 0x02U) != 0U) ? bounded.c_str() : "voxion.fuzz_plugin";
        desc.name = ((data[3] & 0x04U) != 0U) ? bounded.c_str() : "Fuzz Sample";
        desc.version = ((data[3] & 0x08U) != 0U) ? bounded.c_str() : "1.0.0";
        desc.author = "Voxion Labs";
        desc.init_fn = ((data[3] & 0x10U) != 0U) ? &stub_init : nullptr;
        desc.shutdown_fn = ((data[3] & 0x20U) != 0U) ? &stub_shutdown : nullptr;
        desc.fault_fn = ((data[3] & 0x40U) != 0U) ? &stub_fault : nullptr;
        desc.stress_fn = ((data[3] & 0x80U) != 0U) ? &stub_stress : nullptr;

        if (kshar::plugins::validate_plugin_descriptor(&desc, &err) == StatusCode::Ok) {
            PluginRegistry reg;
            if (reg.register_plugin(&desc, "", nullptr, nullptr, &err) == StatusCode::Ok) {
                static_cast<void>(reg.contains(desc.plugin_id));
                static_cast<void>(reg.unregister_plugin(desc.plugin_id));
            }
        }
    }

    return 0;
}
