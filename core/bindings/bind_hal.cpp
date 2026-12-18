// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/hal.hpp"
#include "kshar/types.hpp"

#include <cstddef>
#include <cstdint>
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <new>
#include <stdexcept>
#include <vector>

namespace nb = nanobind;

namespace kshar::bindings {

namespace {

void init_seed_key(kshar::SeedKey* self, std::uint64_t campaign_seed, std::uint64_t run_id,
                   std::uint32_t worker_id, std::uint32_t op_id) noexcept {
    new (self) kshar::SeedKey{campaign_seed, run_id, worker_id, op_id};
}

bool eq_uint128(const kshar::UInt128& a, const kshar::UInt128& b) noexcept {
    return a == b;
}

bool eq_seed_key(const kshar::SeedKey& a, const kshar::SeedKey& b) noexcept {
    return a == b;
}

void reseed_u64(kshar::DeterministicRng& self, std::uint64_t seed) noexcept {
    self.reseed(seed);
}

void reseed_key(kshar::DeterministicRng& self, const kshar::SeedKey& key) noexcept {
    self.reseed(key);
}

std::vector<std::uint64_t> sample_unique_indices_py(kshar::DeterministicRng& self,
                                                    std::uint64_t population, std::size_t count) {
    std::vector<std::uint64_t> out;
    const kshar::StatusCode rc = self.sample_unique_indices(population, count, out);
    if (rc != kshar::StatusCode::Ok) {
        throw std::invalid_argument(kshar::status_message(rc));
    }
    return out;
}

} // namespace

void register_hal(nb::module_& module);

void register_hal(nb::module_& module) {
    nb::enum_<kshar::hal::ClockSource>(module, "ClockSource")
        .value("UNKNOWN", kshar::hal::ClockSource::Unknown)
        .value("RDTSC_INVARIANT", kshar::hal::ClockSource::RdtscInvariant)
        .value("RDTSC_RAW", kshar::hal::ClockSource::RdtscRaw)
        .value("ARM64_CNTVCT", kshar::hal::ClockSource::Arm64Cntvct)
        .value("WIN_QPC", kshar::hal::ClockSource::WinQpc)
        .value("MACH_ABSOLUTE", kshar::hal::ClockSource::MachAbsolute)
        .value("POSIX_MONOTONIC", kshar::hal::ClockSource::PosixMonotonic);

    nb::class_<kshar::hal::TimerCalibration>(module, "TimerCalibration")
        .def(nb::init<>())
        .def_ro("ticks_per_sec", &kshar::hal::TimerCalibration::ticks_per_sec)
        .def_ro("ns_per_tick", &kshar::hal::TimerCalibration::ns_per_tick)
        .def_ro("source", &kshar::hal::TimerCalibration::source)
        .def_ro("invariant_tsc", &kshar::hal::TimerCalibration::invariant_tsc);

    nb::class_<kshar::hal::TopologyInfo>(module, "TopologyInfo")
        .def(nb::init<>())
        .def_ro("logical_cores", &kshar::hal::TopologyInfo::logical_cores)
        .def_ro("physical_cores", &kshar::hal::TopologyInfo::physical_cores)
        .def_ro("numa_nodes", &kshar::hal::TopologyInfo::numa_nodes)
        .def_ro("page_size_bytes", &kshar::hal::TopologyInfo::page_size_bytes)
        .def_ro("cache_line_bytes", &kshar::hal::TopologyInfo::cache_line_bytes)
        .def_ro("total_ram_bytes", &kshar::hal::TopologyInfo::total_ram_bytes)
        .def_ro("l1d_bytes", &kshar::hal::TopologyInfo::l1d_bytes)
        .def_ro("l2_bytes", &kshar::hal::TopologyInfo::l2_bytes)
        .def_ro("l3_bytes", &kshar::hal::TopologyInfo::l3_bytes)
        .def_ro("has_avx2", &kshar::hal::TopologyInfo::has_avx2)
        .def_ro("has_neon", &kshar::hal::TopologyInfo::has_neon)
        .def_ro("arch_name", &kshar::hal::TopologyInfo::arch_name)
        .def_ro("os_name", &kshar::hal::TopologyInfo::os_name);

    nb::class_<kshar::hal::SystemTelemetrySnapshot>(module, "SystemTelemetrySnapshot")
        .def(nb::init<>())
        .def_ro("process_rss_bytes", &kshar::hal::SystemTelemetrySnapshot::process_rss_bytes)
        .def_ro("cpu_temp_celsius", &kshar::hal::SystemTelemetrySnapshot::cpu_temp_celsius)
        .def_ro("cpu_freq_mhz", &kshar::hal::SystemTelemetrySnapshot::cpu_freq_mhz)
        .def_ro("temp_available", &kshar::hal::SystemTelemetrySnapshot::temp_available)
        .def_ro("freq_available", &kshar::hal::SystemTelemetrySnapshot::freq_available);

    module.def("read_monotonic_ticks", &kshar::hal::read_monotonic_ticks,
               "Read raw monotonic clock ticks.");
    module.def("read_serialized_ticks_start", &kshar::hal::read_serialized_ticks_start,
               "Read serialized fence + monotonic start ticks.");
    module.def("read_serialized_ticks_end", &kshar::hal::read_serialized_ticks_end,
               "Read serialized monotonic end ticks.");
    module.def("monotonic_ns", &kshar::hal::monotonic_ns,
               "Read calibrated monotonic timestamp in nanoseconds.");
    module.def("timer_calibration", &kshar::hal::timer_calibration,
               "Return calibrated clock source and ticks/ns conversion parameters.");
    module.def("ticks_to_ns", &kshar::hal::ticks_to_ns, nb::arg("ticks"), nb::arg("calibration"),
               "Convert raw timer ticks to nanoseconds using calibration metadata.");
    module.def("clock_source_name", &kshar::hal::clock_source_name, nb::arg("source"),
               "Return human-readable name for a ClockSource value.");

    module.def("probe_topology", &kshar::hal::probe_topology,
               "Probe host CPU, cache hierarchy, NUMA, SIMD ISA, and RAM topology.");

    module.def("query_process_rss_bytes", &kshar::hal::query_process_rss_bytes,
               "Query current process resident set size (RSS) in bytes.");
    module.def("query_cpu_temperature_celsius", &kshar::hal::query_cpu_temperature_celsius,
               "Query best-effort CPU thermal sensor in Celsius (-1.0 if unavailable).");
    module.def("query_cpu_frequency_mhz", &kshar::hal::query_cpu_frequency_mhz,
               "Query best-effort CPU clock frequency in MHz (0.0 if unavailable).");
    module.def("sample_system_sensors", &kshar::hal::sample_system_sensors,
               "Sample RSS memory, temperature, and frequency sensors in one snapshot.");

    module.def("pin_current_thread_to_core", &kshar::hal::pin_current_thread_to_core,
               nb::arg("core_index"), "Pin the calling thread to a logical core index.");
    module.def("current_cpu_core", &kshar::hal::current_cpu_core,
               "Return current executing logical CPU core index, or -1 if unavailable.");
    module.def("hardware_concurrency_clamped", &kshar::hal::hardware_concurrency_clamped,
               "Return host logical core count clamped to at least 1.");

    nb::class_<kshar::UInt128>(module, "UInt128")
        .def_ro("lo", &kshar::UInt128::lo)
        .def_ro("hi", &kshar::UInt128::hi)
        .def("__eq__", &eq_uint128, nb::is_operator());

    nb::class_<kshar::SeedKey>(module, "SeedKey")
        .def("__init__", &init_seed_key, nb::arg("campaign_seed") = 0ULL, nb::arg("run_id") = 0ULL,
             nb::arg("worker_id") = 0U, nb::arg("op_id") = 0U)
        .def_rw("campaign_seed", &kshar::SeedKey::campaign_seed)
        .def_rw("run_id", &kshar::SeedKey::run_id)
        .def_rw("worker_id", &kshar::SeedKey::worker_id)
        .def_rw("op_id", &kshar::SeedKey::op_id)
        .def("__eq__", &eq_seed_key, nb::is_operator());

    module.def("derive_substream_key", &kshar::derive_substream_key, nb::arg("key"),
               "Derive a deterministic 128-bit substream key from a hierarchical SeedKey.");

    nb::class_<kshar::DeterministicRng>(module, "DeterministicRng")
        .def(nb::init<std::uint64_t>(), nb::arg("seed"))
        .def(nb::init<const kshar::SeedKey&>(), nb::arg("key"))
        .def("reseed", &reseed_key, nb::arg("key"))
        .def("reseed", &reseed_u64, nb::arg("seed"))
        .def("next_u64", &kshar::DeterministicRng::next_u64)
        .def("next_u32", &kshar::DeterministicRng::next_u32)
        .def("next_unit_f64", &kshar::DeterministicRng::next_unit_f64)
        .def("next_unit_f32", &kshar::DeterministicRng::next_unit_f32)
        .def("uniform_index", &kshar::DeterministicRng::uniform_index, nb::arg("bound"))
        .def("bernoulli", &kshar::DeterministicRng::bernoulli, nb::arg("probability"))
        .def("normal_f64", &kshar::DeterministicRng::normal_f64)
        .def("advance", &kshar::DeterministicRng::advance, nb::arg("delta"))
        .def("sample_unique_indices", &sample_unique_indices_py, nb::arg("population"),
             nb::arg("count"));
}

} // namespace kshar::bindings
