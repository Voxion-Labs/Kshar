// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"
#include "kshar/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace nb = nanobind;

namespace kshar::bindings {

kshar::StatusCode tensor_view_from_ndarray_py(const nb::ndarray<nb::device::cpu>& arr,
                                               kshar::TensorView& out_view) noexcept;

namespace {

using kshar::StatusCode;
using kshar::plugins::LoadedPluginRecord;
using kshar::plugins::PluginExecutionStats;
using kshar::plugins::PluginFaultRequest;
using kshar::plugins::PluginKind;
using kshar::plugins::PluginRegistry;
using kshar::plugins::PluginStressRequest;

struct PyLoadedPluginInfo {
    std::string plugin_id;
    std::string name;
    std::string version;
    std::string author;
    std::string library_path;
    PluginKind kind = PluginKind::FaultModel;
};

class PyPluginRegistry {
public:
    PyPluginRegistry() : inner_(std::make_unique<PluginRegistry>()) {}

    [[nodiscard]] std::tuple<StatusCode, std::string, std::string>
    try_load_native(std::string_view library_path) {
        std::string plugin_id;
        std::string err;
        const StatusCode rc =
            kshar::plugins::load_native_plugin(*inner_, library_path, &plugin_id, &err);
        return {rc, plugin_id, err};
    }

    [[nodiscard]] std::string load_native(std::string_view library_path) {
        std::string plugin_id;
        std::string err;
        const StatusCode rc =
            kshar::plugins::load_native_plugin(*inner_, library_path, &plugin_id, &err);
        if (rc == StatusCode::InvalidArgument) {
            throw std::invalid_argument(err.empty() ? status_message(rc) : err);
        }
        if (rc != StatusCode::Ok) {
            throw std::runtime_error(err.empty() ? status_message(rc) : err);
        }
        return plugin_id;
    }

    [[nodiscard]] StatusCode unload(std::string_view plugin_id) {
        return inner_->unregister_plugin(plugin_id);
    }

    void clear() noexcept {
        inner_->clear();
    }

    [[nodiscard]] bool contains(std::string_view plugin_id) const {
        return inner_->contains(plugin_id);
    }

    [[nodiscard]] std::size_t count() const {
        return inner_->size();
    }

    [[nodiscard]] std::vector<PyLoadedPluginInfo> list_plugins() const {
        const std::vector<LoadedPluginRecord> raw = inner_->list_plugins();
        std::vector<PyLoadedPluginInfo> out;
        out.reserve(raw.size());
        for (const LoadedPluginRecord& rec : raw) {
            out.push_back(PyLoadedPluginInfo{
                .plugin_id = rec.plugin_id,
                .name = rec.name,
                .version = rec.version,
                .author = rec.author,
                .library_path = rec.library_path,
                .kind = rec.kind,
            });
        }
        return out;
    }

    [[nodiscard]] std::tuple<StatusCode, PluginExecutionStats>
    execute_fault(std::string_view plugin_id, const nb::ndarray<nb::device::cpu>& arr,
                  std::uint64_t seed, double intensity, std::string_view params_json) {
        TensorView tv{};
        const StatusCode view_rc = tensor_view_from_ndarray_py(arr, tv);
        if (view_rc != StatusCode::Ok) {
            return {view_rc, PluginExecutionStats{}};
        }

        const std::string params_copy(params_json);
        const PluginFaultRequest req{
            .tensor = tv,
            .seed = seed,
            .intensity = intensity,
            .params_json = params_copy.empty() ? nullptr : params_copy.data(),
            .params_len = static_cast<std::uint32_t>(params_copy.size()),
            .reserved = 0U,
        };
        PluginExecutionStats stats{};
        const StatusCode rc = inner_->execute_fault(plugin_id, req, stats);
        return {rc, stats};
    }

    [[nodiscard]] std::tuple<StatusCode, PluginExecutionStats>
    execute_stress(std::string_view plugin_id, std::uint32_t threads, std::uint64_t duration_ms,
                   std::uint64_t max_iterations, std::uint64_t seed,
                   std::string_view params_json) {
        const std::string params_copy(params_json);
        const PluginStressRequest req{
            .threads = threads,
            .reserved = 0U,
            .duration_ms = duration_ms,
            .max_iterations = max_iterations,
            .seed = seed,
            .params_json = params_copy.empty() ? nullptr : params_copy.data(),
            .params_len = static_cast<std::uint32_t>(params_copy.size()),
            .reserved2 = 0U,
        };
        PluginExecutionStats stats{};
        StatusCode rc = StatusCode::InternalError;
        {
            nb::gil_scoped_release release_gil;
            rc = inner_->execute_stress(plugin_id, req, stats);
        }
        return {rc, stats};
    }

private:
    std::unique_ptr<PluginRegistry> inner_;
};

std::tuple<StatusCode, std::string> validate_descriptor_bytes_py(const nb::bytes& raw) {
    std::string err;
    const StatusCode rc = kshar::plugins::validate_plugin_descriptor_bytes(
        static_cast<const std::uint8_t*>(static_cast<const void*>(raw.data())), raw.size(), &err);
    return {rc, err};
}

} // namespace

void register_plugins(nb::module_& module);

void register_plugins(nb::module_& module) {
    nb::enum_<PluginKind>(module, "PluginKind")
        .value("FAULT_MODEL", PluginKind::FaultModel)
        .value("STRESS_KERNEL", PluginKind::StressKernel)
        .value("METRIC_OBSERVER", PluginKind::MetricObserver);

    nb::class_<PluginExecutionStats>(module, "PluginExecutionStats")
        .def(nb::init<>())
        .def_ro("ops_completed", &PluginExecutionStats::ops_completed)
        .def_ro("bytes_touched", &PluginExecutionStats::bytes_touched)
        .def_ro("elapsed_ns", &PluginExecutionStats::elapsed_ns)
        .def_ro("digest", &PluginExecutionStats::digest)
        .def_ro("metric_value", &PluginExecutionStats::metric_value);

    nb::class_<PyLoadedPluginInfo>(module, "LoadedPluginInfo")
        .def_ro("plugin_id", &PyLoadedPluginInfo::plugin_id)
        .def_ro("name", &PyLoadedPluginInfo::name)
        .def_ro("version", &PyLoadedPluginInfo::version)
        .def_ro("author", &PyLoadedPluginInfo::author)
        .def_ro("library_path", &PyLoadedPluginInfo::library_path)
        .def_ro("kind", &PyLoadedPluginInfo::kind);

    nb::class_<PyPluginRegistry>(module, "PluginRegistry")
        .def(nb::init<>())
        .def("try_load_native", &PyPluginRegistry::try_load_native, nb::arg("library_path"))
        .def("load_native", &PyPluginRegistry::load_native, nb::arg("library_path"))
        .def("unload", &PyPluginRegistry::unload, nb::arg("plugin_id"))
        .def("clear", &PyPluginRegistry::clear)
        .def("contains", &PyPluginRegistry::contains, nb::arg("plugin_id"))
        .def("count", &PyPluginRegistry::count)
        .def("__len__", &PyPluginRegistry::count)
        .def("list_plugins", &PyPluginRegistry::list_plugins)
        .def("execute_fault", &PyPluginRegistry::execute_fault, nb::arg("plugin_id"),
             nb::arg("array"), nb::arg("seed") = 0ULL, nb::arg("intensity") = 1.0,
             nb::arg("params_json") = "")
        .def("execute_stress", &PyPluginRegistry::execute_stress, nb::arg("plugin_id"),
             nb::arg("threads") = 1U, nb::arg("duration_ms") = 50ULL,
             nb::arg("max_iterations") = 0ULL, nb::arg("seed") = 0ULL,
             nb::arg("params_json") = "");

    module.def("is_valid_plugin_id", &kshar::plugins::is_valid_plugin_id, nb::arg("plugin_id"),
               "Validate canonical plugin identifier grammar.");
    module.def("is_valid_semver", &kshar::plugins::is_valid_semver, nb::arg("version"),
               "Validate strict MAJOR.MINOR.PATCH plugin semantic version.");
    module.def("validate_plugin_descriptor_bytes", &validate_descriptor_bytes_py, nb::arg("data"),
               "Validate a serialized plugin descriptor wire payload.");
}

} // namespace kshar::bindings
