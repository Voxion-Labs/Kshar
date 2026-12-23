// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#define KSHAR_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

using kshar::StatusCode;
using kshar::plugins::LoadedPluginRecord;
using kshar::plugins::PluginDescriptor;
using kshar::plugins::PluginExecutionStats;
using kshar::plugins::PluginFaultRequest;
using kshar::plugins::PluginHostContext;
using kshar::plugins::PluginKind;
using kshar::plugins::PluginRegistry;
using kshar::plugins::PluginStressRequest;

struct MockPluginState {
    std::uint64_t magic = 0xBEEF1234ULL;
    std::atomic<std::uint64_t>* destroy_counter = nullptr;
    std::uint64_t host_ts_probe = 0U;
};

std::atomic<std::uint64_t> g_init_count{0U};
std::atomic<std::uint64_t> g_shutdown_count{0U};

StatusCode mock_init(const PluginHostContext* host, void** out_state) {
    if (host == nullptr || out_state == nullptr || host->monotonic_ns_fn == nullptr ||
        host->crc32c_fn == nullptr) {
        return StatusCode::PluginAbiMismatch;
    }
    auto* st = new MockPluginState{};
    st->destroy_counter = &g_shutdown_count;
    st->host_ts_probe = host->monotonic_ns_fn();
    g_init_count.fetch_add(1U, std::memory_order_relaxed);
    *out_state = st;
    return StatusCode::Ok;
}

void mock_shutdown(void* state) {
    auto* st = static_cast<MockPluginState*>(state);
    if (st != nullptr) {
        if (st->destroy_counter != nullptr) {
            st->destroy_counter->fetch_add(1U, std::memory_order_relaxed);
        }
        delete st;
    }
}

StatusCode mock_fault_run(void* state, const PluginFaultRequest* req,
                          PluginExecutionStats* out_stats) {
    auto* st = static_cast<MockPluginState*>(state);
    if (st == nullptr || req == nullptr || out_stats == nullptr || req->tensor.data == nullptr) {
        return StatusCode::InvalidArgument;
    }
    auto* elem = static_cast<float*>(req->tensor.data);
    *elem = -(*elem);
    out_stats->ops_completed = 1ULL;
    out_stats->bytes_touched = sizeof(float);
    out_stats->digest = st->magic ^ req->seed;
    return StatusCode::Ok;
}

StatusCode mock_stress_run(void* /*state*/, const PluginStressRequest* req,
                           PluginExecutionStats* out_stats) {
    if (req == nullptr || out_stats == nullptr) {
        return StatusCode::InvalidArgument;
    }
    out_stats->ops_completed = req->max_iterations > 0U ? req->max_iterations : 64ULL;
    out_stats->metric_value = 12.5;
    out_stats->digest = req->seed ^ 0xA5A5U;
    return StatusCode::Ok;
}

StatusCode failing_init(const PluginHostContext* /*host*/, void** /*out_state*/) {
    return StatusCode::InternalError;
}

int test_descriptor_validation() {
    using kshar::plugins::is_valid_plugin_id;
    using kshar::plugins::is_valid_semver;
    using kshar::plugins::validate_plugin_descriptor;
    using kshar::plugins::validate_plugin_descriptor_bytes;

    KSHAR_CHECK(is_valid_plugin_id("voxion.sample_1"));
    KSHAR_CHECK(!is_valid_plugin_id("ab"));
    KSHAR_CHECK(!is_valid_plugin_id("BadCap"));
    KSHAR_CHECK(!is_valid_plugin_id("../traversal"));
    KSHAR_CHECK(!is_valid_plugin_id("abc..def"));

    KSHAR_CHECK(is_valid_semver("1.0.0"));
    KSHAR_CHECK(is_valid_semver("0.12.345"));
    KSHAR_CHECK(!is_valid_semver("1.0"));
    KSHAR_CHECK(!is_valid_semver("01.0.0"));
    KSHAR_CHECK(!is_valid_semver("1.0.0.1"));

    PluginDescriptor valid{};
    valid.kind = PluginKind::FaultModel;
    valid.plugin_id = "voxion.test_fault";
    valid.name = "Test Fault";
    valid.version = "1.0.0";
    valid.author = "Voxion Labs";
    valid.init_fn = &mock_init;
    valid.shutdown_fn = &mock_shutdown;
    valid.fault_fn = &mock_fault_run;

    std::string err;
    KSHAR_CHECK(validate_plugin_descriptor(&valid, &err) == StatusCode::Ok);
    KSHAR_CHECK(err.empty());

    PluginDescriptor bad_magic = valid;
    bad_magic.magic = 0x12345678U;
    KSHAR_CHECK(validate_plugin_descriptor(&bad_magic, &err) == StatusCode::PluginAbiMismatch);

    PluginDescriptor bad_pair = valid;
    bad_pair.shutdown_fn = nullptr;
    KSHAR_CHECK(validate_plugin_descriptor(&bad_pair, &err) == StatusCode::PluginAbiMismatch);

    PluginDescriptor missing_stress = valid;
    missing_stress.kind = PluginKind::StressKernel;
    KSHAR_CHECK(validate_plugin_descriptor(&missing_stress, &err) == StatusCode::PluginAbiMismatch);

    // Serialized bytes validator check (fuzz wire parity).
    const std::string id = "voxion.byte_test";
    const std::string name = "Byte Plugin";
    const std::string ver = "1.2.3";
    const std::string author = "Voxion Labs";
    std::vector<std::uint8_t> blob(kshar::plugins::kPluginSerializedHeaderBytes + id.size() +
                                   name.size() + ver.size() + author.size(),
                                   0U);
    auto write32 = [&](std::size_t off, std::uint32_t v) {
        blob[off + 0U] = static_cast<std::uint8_t>(v & 0xFFU);
        blob[off + 1U] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
        blob[off + 2U] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
        blob[off + 3U] = static_cast<std::uint8_t>((v >> 24U) & 0xFFU);
    };
    write32(0U, kshar::plugins::kPluginAbiMagic);
    write32(4U, static_cast<std::uint32_t>(sizeof(PluginDescriptor)));
    write32(8U, kshar::plugins::kPluginAbiMajor);
    write32(12U, kshar::plugins::kPluginAbiMinor);
    blob[16] = static_cast<std::uint8_t>(PluginKind::FaultModel);
    blob[24] = static_cast<std::uint8_t>(id.size());
    blob[25] = static_cast<std::uint8_t>(name.size());
    blob[26] = static_cast<std::uint8_t>(ver.size());
    blob[27] = static_cast<std::uint8_t>(author.size());
    blob[28] = 0x07U; // init + shutdown + fault

    std::size_t cursor = kshar::plugins::kPluginSerializedHeaderBytes;
    for (const std::string& field : {id, name, ver, author}) {
        std::memcpy(blob.data() + cursor, field.data(), field.size());
        cursor += field.size();
    }
    KSHAR_CHECK(validate_plugin_descriptor_bytes(blob.data(), blob.size(), &err) == StatusCode::Ok);

    blob.pop_back();
    KSHAR_CHECK(validate_plugin_descriptor_bytes(blob.data(), blob.size(), &err) ==
                StatusCode::InvalidArgument);
    return 0;
}

int test_registry_lifecycle_and_execution() {
    g_init_count.store(0U, std::memory_order_relaxed);
    g_shutdown_count.store(0U, std::memory_order_relaxed);

    PluginDescriptor fault_desc{};
    fault_desc.kind = PluginKind::FaultModel;
    fault_desc.plugin_id = "voxion.mock_fault";
    fault_desc.name = "Mock Fault";
    fault_desc.version = "1.0.0";
    fault_desc.author = "Voxion Labs";
    fault_desc.init_fn = &mock_init;
    fault_desc.shutdown_fn = &mock_shutdown;
    fault_desc.fault_fn = &mock_fault_run;

    PluginDescriptor stress_desc{};
    stress_desc.kind = PluginKind::StressKernel;
    stress_desc.plugin_id = "voxion.mock_stress";
    stress_desc.name = "Mock Stress";
    stress_desc.version = "2.1.0";
    stress_desc.author = "Voxion Labs";
    stress_desc.stress_fn = &mock_stress_run;

    PluginDescriptor bad_init_desc = fault_desc;
    bad_init_desc.plugin_id = "voxion.fail_init";
    bad_init_desc.init_fn = &failing_init;

    {
        PluginRegistry reg;
        std::string err;
        KSHAR_CHECK(reg.register_plugin(&fault_desc, "", nullptr, nullptr, &err) == StatusCode::Ok);
        KSHAR_CHECK(reg.register_plugin(&fault_desc, "", nullptr, nullptr, &err) ==
                    StatusCode::InvalidArgument);
        KSHAR_CHECK(reg.register_plugin(&stress_desc, "", nullptr, nullptr, &err) == StatusCode::Ok);
        KSHAR_CHECK(reg.register_plugin(&bad_init_desc, "", nullptr, nullptr, &err) ==
                    StatusCode::InternalError);
        KSHAR_CHECK(reg.size() == 2U);
        KSHAR_CHECK(reg.contains("voxion.mock_fault"));
        KSHAR_CHECK(!reg.contains("voxion.fail_init"));

        float val = 3.25F;
        PluginFaultRequest freq{};
        freq.tensor.data = &val;
        freq.tensor.dtype = kshar::DType::Float32;
        freq.tensor.ndim = 1U;
        freq.tensor.writable = true;
        freq.tensor.shape[0] = 1;
        freq.tensor.byte_strides[0] = static_cast<std::int64_t>(sizeof(float));
        freq.seed = 42ULL;

        PluginExecutionStats stats{};
        KSHAR_CHECK(reg.execute_fault("voxion.mock_fault", freq, stats) == StatusCode::Ok);
        KSHAR_CHECK(val == -3.25F);
        KSHAR_CHECK(stats.ops_completed == 1ULL);
        KSHAR_CHECK(stats.digest == (0xBEEF1234ULL ^ 42ULL));

        PluginStressRequest sreq{};
        sreq.max_iterations = 256ULL;
        sreq.seed = 7ULL;
        KSHAR_CHECK(reg.execute_stress("voxion.mock_stress", sreq, stats) == StatusCode::Ok);
        KSHAR_CHECK(stats.ops_completed == 256ULL);
        KSHAR_CHECK(reg.execute_stress("voxion.mock_fault", sreq, stats) ==
                    StatusCode::NotSupported);

        const std::vector<LoadedPluginRecord> recs = reg.list_plugins();
        KSHAR_CHECK(recs.size() == 2U);

        KSHAR_CHECK(reg.unregister_plugin("voxion.mock_stress") == StatusCode::Ok);
        KSHAR_CHECK(reg.unregister_plugin("voxion.missing") == StatusCode::OutOfBounds);
    }

    KSHAR_CHECK(g_init_count.load(std::memory_order_relaxed) == 1ULL);
    KSHAR_CHECK(g_shutdown_count.load(std::memory_order_relaxed) == 1ULL);
    return 0;
}

int test_native_loader_error_guards() {
    PluginRegistry reg;
    std::string loaded_id;
    std::string err;

    KSHAR_CHECK(kshar::plugins::load_native_plugin(reg, "", &loaded_id, &err) ==
                StatusCode::InvalidArgument);
    KSHAR_CHECK(!err.empty());

    const std::string dir_path = std::filesystem::temp_directory_path().string();
    KSHAR_CHECK(kshar::plugins::load_native_plugin(reg, dir_path, &loaded_id, &err) ==
                StatusCode::InvalidArgument);

    KSHAR_CHECK(kshar::plugins::load_native_plugin(
                    reg, "/nonexistent_kshar_plugin_dir/missing_plugin.so", &loaded_id, &err) ==
                StatusCode::PluginLoadFailed);
    KSHAR_CHECK(!err.empty());
    KSHAR_CHECK(loaded_id.empty());
    return 0;
}

} // namespace

int main() {
    if (test_descriptor_validation() != 0) {
        return 1;
    }
    if (test_registry_lifecycle_and_execution() != 0) {
        return 1;
    }
    if (test_native_loader_error_guards() != 0) {
        return 1;
    }
    return 0;
}
