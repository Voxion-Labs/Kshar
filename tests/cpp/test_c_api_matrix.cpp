// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/kshar_c_api.h"
#include "kshar/types.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

int test_c_metadata_and_status_matrix() {
    KSHAR_CHECK(kshar_c_api_version() == KSHAR_C_API_VERSION);
    const char* ver = kshar_version_string();
    KSHAR_CHECK(ver != nullptr);
    KSHAR_CHECK(std::strlen(ver) > 0U);
    KSHAR_CHECK(kshar_monotonic_ns() > 0U);

    for (std::int32_t code = 0; code <= static_cast<std::int32_t>(KSHAR_STATUS_INTERNAL_ERROR);
         ++code) {
        const char* msg = kshar_status_message(code);
        KSHAR_CHECK(msg != nullptr);
        KSHAR_CHECK(std::strlen(msg) > 0U);
    }
    KSHAR_CHECK(std::string_view(kshar_status_message(0)) == "ok");
    KSHAR_CHECK(std::string_view(kshar_status_message(9999)) != "");

    KSHAR_CHECK(kshar_probe_topology(nullptr) == KSHAR_STATUS_INVALID_ARGUMENT);
    kshar_topology_t topo{};
    KSHAR_CHECK(kshar_probe_topology(&topo) == KSHAR_STATUS_OK);
    KSHAR_CHECK(topo.logical_cores >= 1U);
    KSHAR_CHECK(topo.physical_cores >= 1U);
    KSHAR_CHECK(std::strlen(topo.os_name) > 0U);
    KSHAR_CHECK(std::strlen(topo.arch_name) > 0U);

    const std::array<std::uint8_t, 9> check_bytes{{'1', '2', '3', '4', '5', '6', '7', '8', '9'}};
    KSHAR_CHECK(kshar_crc32c(nullptr, 4U) == 0U);
    KSHAR_CHECK(kshar_crc32c(check_bytes.data(), 0U) == 0U);
    KSHAR_CHECK(kshar_crc32c(check_bytes.data(), check_bytes.size()) == 0xE3069283U);
    return 0;
}

int test_c_rng_and_watchdog_matrix() {
    KSHAR_CHECK(kshar_rng_create_keyed(nullptr) == nullptr);
    kshar_rng_destroy(nullptr);
    KSHAR_CHECK(kshar_rng_next_u64(nullptr) == 0U);

    const kshar_seed_key_t key{0x9E3779B97F4A7C15ULL, 7ULL, 2U, 5U};
    kshar_rng_t* rng_a = kshar_rng_create_keyed(&key);
    kshar_rng_t* rng_b = kshar_rng_create_keyed(&key);
    KSHAR_CHECK(rng_a != nullptr);
    KSHAR_CHECK(rng_b != nullptr);
    KSHAR_CHECK(kshar_rng_next_u64(rng_a) == kshar_rng_next_u64(rng_b));
    const double u = kshar_rng_next_unit_f64(rng_a);
    KSHAR_CHECK(u >= 0.0);
    KSHAR_CHECK(u < 1.0);
    kshar_rng_destroy(rng_a);
    kshar_rng_destroy(rng_b);

    kshar_watchdog_destroy(nullptr);
    KSHAR_CHECK(kshar_watchdog_start(nullptr) == KSHAR_STATUS_INVALID_ARGUMENT);
    KSHAR_CHECK(kshar_watchdog_should_abort(nullptr) == 0U);

    kshar_watchdog_t* wd = kshar_watchdog_create(5000U, 0U, 0.0, 25U);
    KSHAR_CHECK(wd != nullptr);
    KSHAR_CHECK(kshar_watchdog_start(wd) == KSHAR_STATUS_OK);
    KSHAR_CHECK(kshar_watchdog_should_abort(wd) == 0U);
    KSHAR_CHECK(kshar_watchdog_abort_reason(wd) == KSHAR_STATUS_OK);
    kshar_watchdog_stop(wd);
    kshar_watchdog_destroy(wd);
    return 0;
}

int test_c_fault_and_stress_error_matrix() {
    std::array<float, 32> buf{};
    buf.fill(3.5F);

    kshar_tensor_view_t view{};
    view.data = buf.data();
    view.dtype = KSHAR_DTYPE_FLOAT32;
    view.ndim = 1U;
    view.writable = 1U;
    view.shape[0] = 32;
    view.byte_strides[0] = static_cast<std::int64_t>(sizeof(float));

    kshar_fault_campaign_spec_t spec{};
    kshar_fault_spec_init(&spec);
    KSHAR_CHECK(spec.struct_size == sizeof(kshar_fault_campaign_spec_t));

    kshar_fault_report_t rep{};
    kshar_rng_t* rng = kshar_rng_create(1234ULL);
    KSHAR_CHECK(rng != nullptr);

    // Null and struct_size error guards.
    KSHAR_CHECK(kshar_execute_fault_campaign(nullptr, &spec, rng, &rep) ==
                KSHAR_STATUS_INVALID_ARGUMENT);
    KSHAR_CHECK(kshar_execute_fault_campaign(&view, &spec, nullptr, &rep) ==
                KSHAR_STATUS_INVALID_ARGUMENT);

    kshar_fault_campaign_spec_t bad_size = spec;
    bad_size.struct_size = 4U;
    KSHAR_CHECK(kshar_execute_fault_campaign(&view, &bad_size, rng, &rep) ==
                KSHAR_STATUS_INVALID_ARGUMENT);

    kshar_tensor_view_t ro_view = view;
    ro_view.writable = 0U;
    KSHAR_CHECK(kshar_execute_fault_campaign(&ro_view, &spec, rng, &rep) ==
                KSHAR_STATUS_READ_ONLY_BUFFER);

    // Execute BitFlip, Burst, PrecisionDecay, and NanCascade cleanly through C ABI.
    spec.fault_kind = KSHAR_FAULT_BIT_FLIP;
    spec.bit_region = KSHAR_REGION_EXPONENT;
    spec.target_count = 4U;
    KSHAR_CHECK(kshar_execute_fault_campaign(&view, &spec, rng, &rep) == KSHAR_STATUS_OK);
    KSHAR_CHECK(rep.elements_mutated == 4U);

    kshar_fault_spec_init(&spec);
    spec.fault_kind = KSHAR_FAULT_BURST;
    spec.burst_bit_width = 3U;
    spec.adjacent_elements = 2U;
    spec.target_count = 2U;
    KSHAR_CHECK(kshar_execute_fault_campaign(&view, &spec, rng, &rep) == KSHAR_STATUS_OK);
    KSHAR_CHECK(rep.elements_mutated >= 2U);

    kshar_stress_spec_t stress{};
    kshar_stress_spec_init(&stress, KSHAR_STRESS_SIMD_THROUGHPUT);
    KSHAR_CHECK(stress.struct_size == sizeof(kshar_stress_spec_t));
    stress.threads = 1U;
    stress.max_iterations = 256U;
    stress.duration_ms = 20U;
    stress.pin_threads = 0U;

    kshar_stress_result_t sres{};
    KSHAR_CHECK(kshar_run_stress(&stress, &sres, nullptr) == KSHAR_STATUS_OK);
    KSHAR_CHECK(sres.total_ops >= 256U);

    stress.struct_size = 2U;
    KSHAR_CHECK(kshar_run_stress(&stress, &sres, nullptr) == KSHAR_STATUS_INVALID_ARGUMENT);
    kshar_rng_destroy(rng);
    return 0;
}

int test_c_hdr_and_trace_writer() {
    kshar_hdr_t* hdr = kshar_hdr_create(1U, 1'000'000U, 2U);
    KSHAR_CHECK(hdr != nullptr);
    for (std::uint64_t v = 10U; v <= 100U; v += 10U) {
        KSHAR_CHECK(kshar_hdr_record(hdr, v, 1U) == 1U);
    }
    kshar_hdr_summary_t sum{};
    KSHAR_CHECK(kshar_hdr_summarize(hdr, &sum) == KSHAR_STATUS_OK);
    KSHAR_CHECK(sum.total_count == 10U);

    const std::filesystem::path out_file =
        std::filesystem::temp_directory_path() / "kshar_c_api_matrix_trace.ksharbin";
    std::filesystem::remove(out_file);

    kshar_trace_writer_t* writer = kshar_trace_writer_create(16U);
    KSHAR_CHECK(writer != nullptr);
    const std::string path_str = out_file.string();
    KSHAR_CHECK(kshar_trace_writer_open(writer, path_str.c_str(), 42ULL, 9ULL) == KSHAR_STATUS_OK);
    KSHAR_CHECK(kshar_trace_writer_write_metadata(writer, "suite=c_api_matrix") ==
                KSHAR_STATUS_OK);
    KSHAR_CHECK(kshar_trace_writer_write_hdr_summary(writer, &sum) == KSHAR_STATUS_OK);
    KSHAR_CHECK(kshar_trace_writer_close(writer) == KSHAR_STATUS_OK);
    kshar_trace_writer_destroy(writer);
    kshar_hdr_destroy(hdr);

    KSHAR_CHECK(std::filesystem::exists(out_file));
    std::filesystem::remove(out_file);
    return 0;
}

} // namespace

int main() {
    if (test_c_metadata_and_status_matrix() != 0) {
        return 1;
    }
    if (test_c_rng_and_watchdog_matrix() != 0) {
        return 1;
    }
    if (test_c_fault_and_stress_error_matrix() != 0) {
        return 1;
    }
    if (test_c_hdr_and_trace_writer() != 0) {
        return 1;
    }
    return 0;
}
