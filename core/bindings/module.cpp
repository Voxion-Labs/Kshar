// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/types.hpp"
#include "kshar/version.hpp"

#include <nanobind/nanobind.h>
#include <nanobind/stl/string_view.h>

namespace nb = nanobind;

namespace kshar::bindings {

#ifdef KSHAR_HAS_BIND_HAL
void register_hal(nb::module_& module);
#endif

#ifdef KSHAR_HAS_BIND_FAULT
void register_fault(nb::module_& module);
#endif

#ifdef KSHAR_HAS_BIND_STRESS
void register_stress(nb::module_& module);
#endif

#ifdef KSHAR_HAS_BIND_TELEMETRY
void register_telemetry(nb::module_& module);
#endif

#ifdef KSHAR_HAS_BIND_PLUGINS
void register_plugins(nb::module_& module);
#endif

} // namespace kshar::bindings

NB_MODULE(_core, m) {
    m.doc() = "Kshar C++20 bare-metal runtime, fault injection, stress, and telemetry bridge";
    m.attr("__version__") = kshar::core_build_version();
    m.attr("abi_version") = kshar::kAbiVersion;
    m.attr("cache_line_bytes") = kshar::kCacheLineBytes;

    nb::enum_<kshar::StatusCode>(m, "StatusCode")
        .value("OK", kshar::StatusCode::Ok)
        .value("INVALID_ARGUMENT", kshar::StatusCode::InvalidArgument)
        .value("OUT_OF_BOUNDS", kshar::StatusCode::OutOfBounds)
        .value("READ_ONLY_BUFFER", kshar::StatusCode::ReadOnlyBuffer)
        .value("UNSUPPORTED_DTYPE", kshar::StatusCode::UnsupportedDType)
        .value("INVALID_STRIDE", kshar::StatusCode::InvalidStride)
        .value("ALIGNMENT_ERROR", kshar::StatusCode::AlignmentError)
        .value("TIMEOUT", kshar::StatusCode::Timeout)
        .value("MEMORY_LIMIT_EXCEEDED", kshar::StatusCode::MemoryLimitExceeded)
        .value("THERMAL_ABORT", kshar::StatusCode::ThermalAbort)
        .value("SANDBOX_FAULT", kshar::StatusCode::SandboxFault)
        .value("PLUGIN_ABI_MISMATCH", kshar::StatusCode::PluginAbiMismatch)
        .value("PLUGIN_LOAD_FAILED", kshar::StatusCode::PluginLoadFailed)
        .value("CORRUPT_TRACE", kshar::StatusCode::CorruptTrace)
        .value("IO_ERROR", kshar::StatusCode::IoError)
        .value("NOT_SUPPORTED", kshar::StatusCode::NotSupported)
        .value("INTERNAL_ERROR", kshar::StatusCode::InternalError);

    nb::enum_<kshar::DType>(m, "DType")
        .value("FLOAT64", kshar::DType::Float64)
        .value("FLOAT32", kshar::DType::Float32)
        .value("FLOAT16", kshar::DType::Float16)
        .value("BFLOAT16", kshar::DType::BFloat16)
        .value("FLOAT8_E4M3", kshar::DType::Float8E4M3)
        .value("FLOAT8_E5M2", kshar::DType::Float8E5M2)
        .value("INT32", kshar::DType::Int32)
        .value("INT16", kshar::DType::Int16)
        .value("INT8", kshar::DType::Int8)
        .value("UINT8", kshar::DType::UInt8);

    m.def("core_build_version", &kshar::core_build_version,
          "Return compiled C++20 core version.");
    m.def("status_message", &kshar::status_message, "Return human-readable status message.");

#ifdef KSHAR_HAS_BIND_HAL
    kshar::bindings::register_hal(m);
#endif
#ifdef KSHAR_HAS_BIND_FAULT
    kshar::bindings::register_fault(m);
#endif
#ifdef KSHAR_HAS_BIND_STRESS
    kshar::bindings::register_stress(m);
#endif
#ifdef KSHAR_HAS_BIND_TELEMETRY
    kshar::bindings::register_telemetry(m);
#endif
#ifdef KSHAR_HAS_BIND_PLUGINS
    kshar::bindings::register_plugins(m);
#endif
}
