# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Verification tests for the compiled nanobind C++20 bridge and core metadata."""

from __future__ import annotations

import subprocess
import sys
from types import ModuleType

import numpy as np
import pytest

import kshar
from kshar.config import KsharConfig
from kshar.exceptions import KsharConfigError


def test_core_module_metadata(core_module: ModuleType) -> None:
    assert kshar.core_available() is True
    assert kshar.__version__ == "0.1.0"
    assert core_module.__version__ == "0.1.0"
    assert kshar.core_build_version() == "0.1.0"
    assert int(core_module.abi_version) == 1
    assert int(core_module.cache_line_bytes) == 64


def test_core_enums_and_status_messages(core_module: ModuleType) -> None:
    assert core_module.status_message(core_module.StatusCode.OK) == "ok"
    assert (
        core_module.status_message(core_module.StatusCode.READ_ONLY_BUFFER)
        == "target buffer is read-only"
    )
    assert core_module.DType.FLOAT32 != core_module.DType.FLOAT64


def test_config_validation() -> None:
    cfg = KsharConfig()
    assert cfg.wall_timeout_ms == 30_000
    with pytest.raises(KsharConfigError):
        KsharConfig(seed=-1)
    with pytest.raises(KsharConfigError):
        KsharConfig(max_temp_celsius=200.0)


def test_python_module_entrypoint() -> None:
    out = subprocess.check_output(
        [sys.executable, "-m", "kshar", "--version"],
        text=True,
    ).strip()
    assert out == "kshar 0.1.0"


def test_hal_topology_and_timers(core_module: ModuleType) -> None:
    topo = core_module.probe_topology()
    assert topo.logical_cores >= 1
    assert 1 <= topo.physical_cores <= topo.logical_cores
    assert topo.page_size_bytes >= 4096
    assert topo.cache_line_bytes >= 32
    assert topo.total_ram_bytes > 0
    assert topo.os_name in {"linux", "windows", "macos"}
    assert len(topo.arch_name) > 0

    cal = core_module.timer_calibration()
    assert cal.ticks_per_sec > 0
    assert cal.ns_per_tick > 0.0
    assert cal.source != core_module.ClockSource.UNKNOWN
    assert len(core_module.clock_source_name(cal.source)) > 0

    t0 = core_module.monotonic_ns()
    t1 = core_module.monotonic_ns()
    assert t1 >= t0
    assert core_module.hardware_concurrency_clamped() == topo.logical_cores

    snap = core_module.sample_system_sensors()
    assert snap.process_rss_bytes > 0
    assert isinstance(core_module.current_cpu_core(), int)


def test_deterministic_rng_and_substream_bindings(core_module: ModuleType) -> None:
    k0 = core_module.SeedKey(campaign_seed=100, run_id=2, worker_id=1, op_id=3)
    k1 = core_module.SeedKey(campaign_seed=100, run_id=2, worker_id=1, op_id=4)
    assert k0 == core_module.SeedKey(100, 2, 1, 3)
    assert core_module.derive_substream_key(k0) == core_module.derive_substream_key(k0)
    assert core_module.derive_substream_key(k0) != core_module.derive_substream_key(k1)

    r_a = core_module.DeterministicRng(k0)
    r_b = core_module.DeterministicRng(k0)
    for _ in range(16):
        assert r_a.next_u64() == r_b.next_u64()
        u = r_a.next_unit_f64()
        assert 0.0 <= u < 1.0
        assert u == r_b.next_unit_f64()
        assert r_a.uniform_index(37) == r_b.uniform_index(37)
        assert r_a.normal_f64() == r_b.normal_f64()

    r_a.reseed(12345)
    r_c = core_module.DeterministicRng(12345)
    r_a.advance(32)
    for _ in range(32):
        r_c.next_u64()
    assert r_a.next_u64() == r_c.next_u64()

    sample = r_a.sample_unique_indices(500, 32)
    assert len(sample) == 32
    assert len(set(sample)) == 32
    assert all(0 <= idx < 500 for idx in sample)

    with pytest.raises(ValueError):
        r_a.sample_unique_indices(4, 5)


def test_zero_copy_numpy_bitflip_mutation(core_module: ModuleType) -> None:
    arr = np.arange(1, 17, dtype=np.float32).reshape(4, 4)
    ptr_before = arr.ctypes.data
    expected = -arr.copy()

    spec = core_module.BitFlipSpec(
        region=core_module.BitRegion.SIGN,
        injection_rate=1.0,
    )
    rng = core_module.DeterministicRng(2026)
    report = core_module.inject_tensor_bitflips(arr, spec, rng)

    assert report.status == core_module.StatusCode.OK
    assert report.total_elements == 16
    assert report.elements_mutated == 16
    assert report.bits_flipped == 16
    assert arr.ctypes.data == ptr_before
    np.testing.assert_array_equal(arr, expected)


def test_zero_copy_strided_negative_and_readonly_numpy(core_module: ModuleType) -> None:
    backing = np.arange(1, 25, dtype=np.float32)
    strided_view = backing[::2].reshape(3, 4)
    spec = core_module.BitFlipSpec(
        region=core_module.BitRegion.SIGN,
        injection_rate=1.0,
    )

    rng = core_module.DeterministicRng(77)
    rep_strided = core_module.inject_tensor_bitflips(strided_view, spec, rng)
    assert rep_strided.status == core_module.StatusCode.OK
    assert rep_strided.total_elements == 12
    assert rep_strided.elements_mutated == 12
    assert np.all(backing[::2] < 0.0)
    assert np.all(backing[1::2] > 0.0)

    neg_view = backing[11:0:-2]
    rep_neg = core_module.inject_tensor_bitflips(neg_view, spec, rng)
    assert rep_neg.status == core_module.StatusCode.OK
    assert rep_neg.elements_mutated == 6
    assert np.all(backing[1:12:2] < 0.0)
    assert np.all(backing[13::2] > 0.0)

    readonly_arr = np.ones((2, 2), dtype=np.float64)
    readonly_arr.setflags(write=False)
    rep_ro = core_module.inject_tensor_bitflips(readonly_arr, spec, rng)
    assert rep_ro.status == core_module.StatusCode.READ_ONLY_BUFFER
    np.testing.assert_array_equal(readonly_arr, np.ones((2, 2), dtype=np.float64))


def test_kshot_determinism_and_bit_classifiers(core_module: ModuleType) -> None:
    a = np.linspace(1.0, 32.0, 32, dtype=np.float64)
    b = a.copy()

    spec = core_module.BitFlipSpec(
        region=core_module.BitRegion.MANTISSA,
        bits_per_element=2,
        target_count=7,
    )
    rep_a = core_module.inject_tensor_bitflips(a, spec, core_module.DeterministicRng(999))
    rep_b = core_module.inject_tensor_bitflips(b, spec, core_module.DeterministicRng(999))

    assert rep_a.status == core_module.StatusCode.OK
    assert rep_a.elements_mutated == 7
    assert rep_a.bits_flipped == 14
    assert rep_b.elements_mutated == 7
    np.testing.assert_array_equal(a.view(np.uint64), b.view(np.uint64))

    assert core_module.is_bits_nan_or_inf(0x7F800000, core_module.DType.FLOAT32)
    assert not core_module.is_bits_nan_or_inf(0x7E, core_module.DType.FLOAT8_E4M3)
    assert core_module.is_bits_nan_or_inf(0x7F, core_module.DType.FLOAT8_E4M3)
    assert core_module.is_bits_subnormal(0x00000001, core_module.DType.FLOAT32)

    mask = core_module.resolve_bit_mask(
        core_module.DType.FLOAT32, spec, core_module.DeterministicRng(1)
    )
    assert int(mask).bit_count() == 2
    assert (int(mask) & ~((1 << 23) - 1)) == 0


def test_hardware_stress_phase10_bindings(core_module: ModuleType) -> None:
    common = core_module.StressCommonConfig(
        threads=2,
        duration_ms=0,
        max_iterations=2048,
        pin_threads=False,
        seed=42,
    )

    fs_res = core_module.run_false_sharing(
        core_module.FalseSharingSpec(common=common, padded_baseline=False, stride_bytes=8)
    )
    assert fs_res.status == core_module.StatusCode.OK
    assert fs_res.threads_used == 2
    assert fs_res.total_ops >= 2048

    lc_res = core_module.run_lock_contention(
        core_module.LockContentionSpec(
            common=common,
            primitive=core_module.ContentionPrimitive.ATOMIC_CAS,
            critical_section_work=4,
        )
    )
    assert lc_res.status == core_module.StatusCode.OK
    assert lc_res.total_ops >= 2048

    cl_res = core_module.run_cache_ladder(
        core_module.CacheLadderSpec(
            common=common,
            working_set_bytes=4096,
            stride_bytes=64,
            hops_per_batch=128,
        )
    )
    assert cl_res.status == core_module.StatusCode.OK
    assert cl_res.total_ops >= 2048

    bm_res = core_module.run_branch_misprediction(
        core_module.BranchMispredictionSpec(
            common=common,
            table_len=1024,
            taken_probability=0.5,
        )
    )
    assert bm_res.status == core_module.StatusCode.OK
    assert bm_res.total_ops >= 2048

    bad_common = core_module.StressCommonConfig(threads=1, duration_ms=0, max_iterations=0)
    bad_res = core_module.run_false_sharing(core_module.FalseSharingSpec(common=bad_common))
    assert bad_res.status == core_module.StatusCode.INVALID_ARGUMENT


def test_hardware_stress_phase11_bindings(core_module: ModuleType) -> None:
    common = core_module.StressCommonConfig(
        threads=2,
        duration_ms=0,
        max_iterations=2048,
        pin_threads=False,
        seed=99,
    )

    simd_vec = core_module.run_simd_throughput(
        core_module.SimdThroughputSpec(common=common, vector_elements=1024, force_scalar=False)
    )
    assert simd_vec.status == core_module.StatusCode.OK
    assert simd_vec.kind == core_module.StressKind.SIMD_THROUGHPUT
    assert simd_vec.total_ops >= 2048

    simd_scalar = core_module.run_simd_throughput(
        core_module.SimdThroughputSpec(common=common, vector_elements=1024, force_scalar=True)
    )
    assert simd_scalar.status == core_module.StatusCode.OK
    assert simd_scalar.total_ops >= 2048

    tlb_res = core_module.run_tlb_pressure(
        core_module.TlbPressureSpec(
            common=common,
            span_bytes=1 << 20,
            page_stride_bytes=4096,
        )
    )
    assert tlb_res.status == core_module.StatusCode.OK
    assert tlb_res.kind == core_module.StressKind.TLB_PRESSURE
    assert tlb_res.total_ops >= 2048

    for pattern in (0, 1, 2, 3):
        bw_res = core_module.run_memory_bandwidth(
            core_module.MemoryBandwidthSpec(
                common=common,
                buffer_bytes_per_thread=65536,
                pattern=pattern,
            )
        )
        assert bw_res.status == core_module.StatusCode.OK
        assert bw_res.kind == core_module.StressKind.MEMORY_BANDWIDTH
        assert bw_res.total_ops >= 2048

    bad_bw = core_module.run_memory_bandwidth(
        core_module.MemoryBandwidthSpec(common=common, buffer_bytes_per_thread=65536, pattern=99)
    )
    assert bad_bw.status == core_module.StatusCode.INVALID_ARGUMENT


def test_telemetry_phase12_bindings(core_module: ModuleType) -> None:
    spsc = core_module.SpscRingBuffer(5)
    assert spsc.is_valid()
    assert spsc.capacity() == 8
    assert spsc.empty()

    events = [
        core_module.TelemetryEvent(
            timestamp_ns=100 + idx,
            run_id=1,
            op_id=idx,
            payload_u64=idx * 11,
            metric_value=float(idx),
            kind=core_module.EventKind.LATENCY_SAMPLE,
            seq=idx,
        )
        for idx in range(10)
    ]
    assert spsc.try_push_batch(events) == 8
    assert spsc.dropped_count() == 2
    assert spsc.approximate_size() == 8

    popped = spsc.try_pop_batch(10)
    assert len(popped) == 8
    assert [ev.seq for ev in popped] == list(range(8))
    assert spsc.try_pop() is None

    mpsc = core_module.MpscRingBuffer(16)
    assert mpsc.is_valid()
    assert mpsc.try_push(events[3])
    item = mpsc.try_pop()
    assert item is not None
    assert item.seq == 3
    assert item.kind == core_module.EventKind.LATENCY_SAMPLE

    cfg = core_module.HdrHistogramConfig(
        lowest_discernible_value=1,
        highest_trackable_value=1_000_000,
        significant_digits=3,
    )
    hist = core_module.HdrHistogram(cfg)
    assert hist.is_valid()
    assert hist.record_batch(list(range(1, 1001))) == 1000
    summary = hist.summarize()
    assert summary.total_count == 1000
    assert summary.min_value == 1
    assert summary.max_value == 1000
    assert 490.0 <= summary.p50 <= 510.0
    assert 980.0 <= summary.p99 <= 1000.0

    other = core_module.HdrHistogram(cfg)
    assert other.record_corrected(1000, 250)
    assert hist.merge(other) == core_module.StatusCode.OK
    assert hist.total_count() == 1004
    hist.reset()
    assert hist.total_count() == 0


def test_plugins_phase15_bindings(core_module: ModuleType) -> None:
    assert core_module.is_valid_plugin_id("voxion.cache_contention_sample")
    assert not core_module.is_valid_plugin_id("../bad_id")
    assert core_module.is_valid_semver("1.0.0")
    assert not core_module.is_valid_semver("01.0.0")

    status_short, err_short = core_module.validate_plugin_descriptor_bytes(b"short")
    assert status_short == core_module.StatusCode.PLUGIN_ABI_MISMATCH
    assert err_short

    reg = core_module.PluginRegistry()
    assert len(reg) == 0
    assert reg.count() == 0
    assert not reg.contains("voxion.missing")
    assert reg.list_plugins() == []
    assert reg.unload("voxion.missing") == core_module.StatusCode.OUT_OF_BOUNDS

    rc_empty, pid_empty, err_empty = reg.try_load_native("")
    assert rc_empty == core_module.StatusCode.INVALID_ARGUMENT
    assert pid_empty == ""
    assert err_empty

    rc_missing, pid_missing, err_missing = reg.try_load_native("/nonexistent_kshar/plugin.so")
    assert rc_missing == core_module.StatusCode.PLUGIN_LOAD_FAILED
    assert pid_missing == ""
    assert err_missing
