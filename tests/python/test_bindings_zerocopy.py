# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Verification tests for the compiled nanobind C++20 bridge and core metadata."""

from __future__ import annotations

import subprocess
import sys
from types import ModuleType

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
