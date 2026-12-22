// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/stress.hpp"
#include "kshar/types.hpp"

#include <cstdint>
#include <nanobind/nanobind.h>
#include <new>

namespace nb = nanobind;

namespace kshar::bindings {

namespace {

void init_stress_common_config(kshar::stress::StressCommonConfig* self, std::uint32_t threads,
                               std::uint64_t duration_ms, std::uint64_t max_iterations,
                               bool pin_threads, std::uint64_t seed) noexcept {
    new (self) kshar::stress::StressCommonConfig{
        .threads = threads,
        .duration_ms = duration_ms,
        .max_iterations = max_iterations,
        .pin_threads = pin_threads,
        .seed = seed,
    };
}

void init_false_sharing_spec(kshar::stress::FalseSharingSpec* self,
                             const kshar::stress::StressCommonConfig& common, bool padded_baseline,
                             std::uint32_t stride_bytes) noexcept {
    new (self) kshar::stress::FalseSharingSpec{
        .common = common,
        .padded_baseline = padded_baseline,
        .stride_bytes = stride_bytes,
    };
}

void init_lock_contention_spec(kshar::stress::LockContentionSpec* self,
                               const kshar::stress::StressCommonConfig& common,
                               kshar::stress::ContentionPrimitive primitive,
                               std::uint32_t critical_section_work) noexcept {
    new (self) kshar::stress::LockContentionSpec{
        .common = common,
        .primitive = primitive,
        .critical_section_work = critical_section_work,
    };
}

void init_cache_ladder_spec(kshar::stress::CacheLadderSpec* self,
                            const kshar::stress::StressCommonConfig& common,
                            std::uint64_t working_set_bytes, std::uint32_t stride_bytes,
                            std::uint32_t hops_per_batch) noexcept {
    new (self) kshar::stress::CacheLadderSpec{
        .common = common,
        .working_set_bytes = working_set_bytes,
        .stride_bytes = stride_bytes,
        .hops_per_batch = hops_per_batch,
    };
}

void init_branch_misprediction_spec(kshar::stress::BranchMispredictionSpec* self,
                                    const kshar::stress::StressCommonConfig& common,
                                    std::uint64_t table_len, double taken_probability) noexcept {
    new (self) kshar::stress::BranchMispredictionSpec{
        .common = common,
        .table_len = table_len,
        .taken_probability = taken_probability,
    };
}

void init_simd_throughput_spec(kshar::stress::SimdThroughputSpec* self,
                               const kshar::stress::StressCommonConfig& common,
                               std::uint32_t vector_elements, bool force_scalar) noexcept {
    new (self) kshar::stress::SimdThroughputSpec{
        .common = common,
        .vector_elements = vector_elements,
        .force_scalar = force_scalar,
    };
}

void init_tlb_pressure_spec(kshar::stress::TlbPressureSpec* self,
                            const kshar::stress::StressCommonConfig& common,
                            std::uint64_t span_bytes, std::uint32_t page_stride_bytes) noexcept {
    new (self) kshar::stress::TlbPressureSpec{
        .common = common,
        .span_bytes = span_bytes,
        .page_stride_bytes = page_stride_bytes,
    };
}

void init_memory_bandwidth_spec(kshar::stress::MemoryBandwidthSpec* self,
                                const kshar::stress::StressCommonConfig& common,
                                std::uint64_t buffer_bytes_per_thread,
                                std::uint32_t pattern) noexcept {
    new (self) kshar::stress::MemoryBandwidthSpec{
        .common = common,
        .buffer_bytes_per_thread = buffer_bytes_per_thread,
        .pattern = pattern,
    };
}

kshar::stress::StressResult run_false_sharing_py(const kshar::stress::FalseSharingSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_false_sharing(spec, res, nullptr));
    return res;
}

kshar::stress::StressResult run_lock_contention_py(const kshar::stress::LockContentionSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_lock_contention(spec, res, nullptr));
    return res;
}

kshar::stress::StressResult run_cache_ladder_py(const kshar::stress::CacheLadderSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_cache_ladder(spec, res, nullptr));
    return res;
}

kshar::stress::StressResult
run_branch_misprediction_py(const kshar::stress::BranchMispredictionSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_branch_misprediction(spec, res, nullptr));
    return res;
}

kshar::stress::StressResult
run_simd_throughput_py(const kshar::stress::SimdThroughputSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_simd_throughput(spec, res, nullptr));
    return res;
}

kshar::stress::StressResult run_tlb_pressure_py(const kshar::stress::TlbPressureSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_tlb_pressure(spec, res, nullptr));
    return res;
}

kshar::stress::StressResult
run_memory_bandwidth_py(const kshar::stress::MemoryBandwidthSpec& spec) {
    kshar::stress::StressResult res{};
    static_cast<void>(kshar::stress::run_memory_bandwidth(spec, res, nullptr));
    return res;
}

} // namespace

void register_stress(nb::module_& module);

void register_stress(nb::module_& module) {
    nb::enum_<kshar::stress::StressKind>(module, "StressKind")
        .value("FALSE_SHARING", kshar::stress::StressKind::FalseSharing)
        .value("LOCK_CONTENTION", kshar::stress::StressKind::LockContention)
        .value("CACHE_LADDER", kshar::stress::StressKind::CacheLadder)
        .value("BRANCH_MISPREDICTION", kshar::stress::StressKind::BranchMisprediction)
        .value("SIMD_THROUGHPUT", kshar::stress::StressKind::SimdThroughput)
        .value("TLB_PRESSURE", kshar::stress::StressKind::TlbPressure)
        .value("MEMORY_BANDWIDTH", kshar::stress::StressKind::MemoryBandwidth);

    nb::enum_<kshar::stress::ContentionPrimitive>(module, "ContentionPrimitive")
        .value("STD_MUTEX", kshar::stress::ContentionPrimitive::StdMutex)
        .value("SPIN_LOCK_TTAS", kshar::stress::ContentionPrimitive::SpinLockTtas)
        .value("ATOMIC_CAS", kshar::stress::ContentionPrimitive::AtomicCas);

    nb::class_<kshar::stress::StressCommonConfig>(module, "StressCommonConfig")
        .def("__init__", &init_stress_common_config, nb::arg("threads") = 0U,
             nb::arg("duration_ms") = 250ULL, nb::arg("max_iterations") = 0ULL,
             nb::arg("pin_threads") = true, nb::arg("seed") = 0x9E3779B97F4A7C15ULL)
        .def_rw("threads", &kshar::stress::StressCommonConfig::threads)
        .def_rw("duration_ms", &kshar::stress::StressCommonConfig::duration_ms)
        .def_rw("max_iterations", &kshar::stress::StressCommonConfig::max_iterations)
        .def_rw("pin_threads", &kshar::stress::StressCommonConfig::pin_threads)
        .def_rw("seed", &kshar::stress::StressCommonConfig::seed);

    nb::class_<kshar::stress::FalseSharingSpec>(module, "FalseSharingSpec")
        .def("__init__", &init_false_sharing_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{},
             nb::arg("padded_baseline") = false, nb::arg("stride_bytes") = 8U)
        .def_rw("common", &kshar::stress::FalseSharingSpec::common)
        .def_rw("padded_baseline", &kshar::stress::FalseSharingSpec::padded_baseline)
        .def_rw("stride_bytes", &kshar::stress::FalseSharingSpec::stride_bytes);

    nb::class_<kshar::stress::LockContentionSpec>(module, "LockContentionSpec")
        .def("__init__", &init_lock_contention_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{},
             nb::arg("primitive") = kshar::stress::ContentionPrimitive::SpinLockTtas,
             nb::arg("critical_section_work") = 16U)
        .def_rw("common", &kshar::stress::LockContentionSpec::common)
        .def_rw("primitive", &kshar::stress::LockContentionSpec::primitive)
        .def_rw("critical_section_work", &kshar::stress::LockContentionSpec::critical_section_work);

    nb::class_<kshar::stress::CacheLadderSpec>(module, "CacheLadderSpec")
        .def("__init__", &init_cache_ladder_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{},
             nb::arg("working_set_bytes") = 32768ULL, nb::arg("stride_bytes") = 64U,
             nb::arg("hops_per_batch") = 1024U)
        .def_rw("common", &kshar::stress::CacheLadderSpec::common)
        .def_rw("working_set_bytes", &kshar::stress::CacheLadderSpec::working_set_bytes)
        .def_rw("stride_bytes", &kshar::stress::CacheLadderSpec::stride_bytes)
        .def_rw("hops_per_batch", &kshar::stress::CacheLadderSpec::hops_per_batch);

    nb::class_<kshar::stress::BranchMispredictionSpec>(module, "BranchMispredictionSpec")
        .def("__init__", &init_branch_misprediction_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{}, nb::arg("table_len") = 4096ULL,
             nb::arg("taken_probability") = 0.5)
        .def_rw("common", &kshar::stress::BranchMispredictionSpec::common)
        .def_rw("table_len", &kshar::stress::BranchMispredictionSpec::table_len)
        .def_rw("taken_probability", &kshar::stress::BranchMispredictionSpec::taken_probability);

    nb::class_<kshar::stress::SimdThroughputSpec>(module, "SimdThroughputSpec")
        .def("__init__", &init_simd_throughput_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{},
             nb::arg("vector_elements") = 4096U, nb::arg("force_scalar") = false)
        .def_rw("common", &kshar::stress::SimdThroughputSpec::common)
        .def_rw("vector_elements", &kshar::stress::SimdThroughputSpec::vector_elements)
        .def_rw("force_scalar", &kshar::stress::SimdThroughputSpec::force_scalar);

    nb::class_<kshar::stress::TlbPressureSpec>(module, "TlbPressureSpec")
        .def("__init__", &init_tlb_pressure_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{},
             nb::arg("span_bytes") = 64ULL * 1024ULL * 1024ULL,
             nb::arg("page_stride_bytes") = 4096U)
        .def_rw("common", &kshar::stress::TlbPressureSpec::common)
        .def_rw("span_bytes", &kshar::stress::TlbPressureSpec::span_bytes)
        .def_rw("page_stride_bytes", &kshar::stress::TlbPressureSpec::page_stride_bytes);

    nb::class_<kshar::stress::MemoryBandwidthSpec>(module, "MemoryBandwidthSpec")
        .def("__init__", &init_memory_bandwidth_spec,
             nb::arg("common") = kshar::stress::StressCommonConfig{},
             nb::arg("buffer_bytes_per_thread") = 16ULL * 1024ULL * 1024ULL,
             nb::arg("pattern") = 0U)
        .def_rw("common", &kshar::stress::MemoryBandwidthSpec::common)
        .def_rw("buffer_bytes_per_thread",
                &kshar::stress::MemoryBandwidthSpec::buffer_bytes_per_thread)
        .def_rw("pattern", &kshar::stress::MemoryBandwidthSpec::pattern);

    nb::class_<kshar::stress::StressResult>(module, "StressResult")
        .def(nb::init<>())
        .def_ro("status", &kshar::stress::StressResult::status)
        .def_ro("kind", &kshar::stress::StressResult::kind)
        .def_ro("threads_used", &kshar::stress::StressResult::threads_used)
        .def_ro("total_ops", &kshar::stress::StressResult::total_ops)
        .def_ro("bytes_touched", &kshar::stress::StressResult::bytes_touched)
        .def_ro("elapsed_ns", &kshar::stress::StressResult::elapsed_ns)
        .def_ro("ops_per_sec", &kshar::stress::StressResult::ops_per_sec)
        .def_ro("ns_per_op", &kshar::stress::StressResult::ns_per_op)
        .def_ro("bandwidth_gbps", &kshar::stress::StressResult::bandwidth_gbps)
        .def_ro("checksum", &kshar::stress::StressResult::checksum)
        .def_ro("aborted_by_watchdog", &kshar::stress::StressResult::aborted_by_watchdog);

    module.def("run_false_sharing", &run_false_sharing_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute cache-line false-sharing contention stress kernel.");
    module.def("run_lock_contention", &run_lock_contention_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute mutex/spinlock/CAS contention stress kernel.");
    module.def("run_cache_ladder", &run_cache_ladder_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute Sattolo cyclic pointer-chasing cache latency ladder.");
    module.def("run_branch_misprediction", &run_branch_misprediction_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute entropy-driven branch-predictor thrashing stress kernel.");
    module.def("run_simd_throughput", &run_simd_throughput_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute AVX2/NEON/scalar SIMD execution-port stress kernel.");
    module.def("run_tlb_pressure", &run_tlb_pressure_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute guarded virtual-page Sattolo D-TLB pressure kernel.");
    module.def("run_memory_bandwidth", &run_memory_bandwidth_py, nb::arg("spec"),
               nb::call_guard<nb::gil_scoped_release>(),
               "Execute STREAM-pattern multi-threaded memory bandwidth saturation kernel.");
}

} // namespace kshar::bindings
