# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Verification tests for the Python Plugin SDK, manifests, manager, and samples."""

from __future__ import annotations

from pathlib import Path
from typing import Any

import numpy as np
import pytest
from numpy.typing import NDArray

from kshar.exceptions import KsharPluginError
from kshar.ml import NumpyModelAdapter
from kshar.plugins import (
    PluginManager,
    discover_plugin_manifests,
    load_plugin_manifest,
    scaffold_cpp_plugin,
    scaffold_python_plugin,
    validate_plugin_id,
    validate_plugin_semver,
    validate_runtime_parameters,
)


def test_builtin_manifests_and_parameter_validation(repo_root: Path) -> None:
    manifests = discover_plugin_manifests([repo_root / "plugins" / "cpp"])
    ids = [m.plugin_id for m in manifests]
    assert "voxion.cache_contention_sample" in ids
    assert "voxion.exponent_fault_sample" in ids

    validate_plugin_id("voxion.valid_plugin_1")
    validate_plugin_semver("1.2.3")
    with pytest.raises(KsharPluginError):
        validate_plugin_id("INVALID ID!")
    with pytest.raises(KsharPluginError):
        validate_plugin_semver("1.2")


def test_sample_kv_cache_perturbation_and_drift_plugins(repo_root: Path) -> None:
    kv_path = repo_root / "plugins" / "python" / "kv_cache_perturbation.py"
    metric_path = repo_root / "plugins" / "python" / "drift_threshold_metric.py"

    kv_cache_a = np.ones((2, 4, 16, 8), dtype=np.float32) * 1.5
    kv_cache_b = kv_cache_a.copy()
    baseline_copy = kv_cache_a.copy()

    with PluginManager() as mgr:
        kv_info = mgr.load_python(kv_path)
        metric_info = mgr.load_python(metric_path)
        assert kv_info.kind == "fault_model"
        assert metric_info.kind == "metric_probe"

        res_a = mgr.execute_fault(
            kv_info.plugin_id,
            kv_cache_a,
            seed=2026,
            intensity=1.0,
            params={"tail_tokens": 4, "target_count": 6, "region": "exponent"},
        )
        res_b = mgr.execute_fault(
            kv_info.plugin_id,
            kv_cache_b,
            seed=2026,
            intensity=1.0,
            params={"tail_tokens": 4, "target_count": 6, "region": "exponent"},
        )
        assert res_a.ops_completed == 6
        assert res_a.digest == res_b.digest
        np.testing.assert_array_equal(kv_cache_a, kv_cache_b)
        # First 12 tokens must remain completely untouched.
        np.testing.assert_array_equal(kv_cache_a[:, :, :12, :], baseline_copy[:, :, :12, :])

        # Evaluate strict vs relaxed drift thresholds via metric plugin.
        strict_res = mgr.execute_metric(
            metric_info.plugin_id,
            baseline_copy,
            kv_cache_a,
            params={"max_relative_l2": 0.0, "max_ulp_distance": 0},
        )
        assert strict_res.details["passed"] is False
        assert len(strict_res.details["violations"]) >= 1

        pass_res = mgr.execute_metric(
            metric_info.plugin_id,
            baseline_copy,
            baseline_copy,
            params={"max_relative_l2": 0.01, "max_ulp_distance": 0},
        )
        assert pass_res.details["passed"] is True
        assert pass_res.details["violations"] == []


def test_scaffold_all_plugin_kinds_and_load(tmp_path: Path) -> None:
    def _linear_fwd(params: dict[str, NDArray[Any]] | Any, x: NDArray[Any]) -> NDArray[Any]:
        out: NDArray[Any] = x @ params["w"]
        return out

    adapter = NumpyModelAdapter(
        {"w": np.eye(4, dtype=np.float32)},
        _linear_fwd,
        default_seed=11,
    )
    sample_x = np.ones((2, 4), dtype=np.float32)

    with PluginManager() as mgr:
        for kind in ("fault_model", "stress_kernel", "metric_probe", "ml_hook"):
            plugin_dir = tmp_path / f"plugin_{kind}"
            toml_path, py_path = scaffold_python_plugin(
                plugin_dir,
                plugin_id=f"custom.{kind}_demo",
                name=f"Demo {kind}",
                kind=kind,
                version="0.2.0",
            )
            assert toml_path.is_file()
            assert py_path.is_file()

            manifest = load_plugin_manifest(toml_path)
            merged_params = validate_runtime_parameters(
                manifest, {"threshold": 0.05}, intensity=0.5
            )
            assert merged_params["threshold"] == 0.05

            info = mgr.load_python(plugin_dir)
            assert info.kind == kind

            if kind == "fault_model":
                res = mgr.execute_fault(info.plugin_id, np.ones(8, dtype=np.float32), intensity=0.5)
                assert res.ops_completed >= 1
            elif kind == "stress_kernel":
                res = mgr.execute_stress(info.plugin_id, max_iterations=32)
                assert res.ops_completed == 32
            elif kind == "metric_probe":
                res = mgr.execute_metric(
                    info.plugin_id,
                    np.zeros(4, dtype=np.float32),
                    np.ones(4, dtype=np.float32),
                )
                assert res.metric_value == 2.0
            else:
                res = mgr.execute_ml_hook(info.plugin_id, adapter, sample_x)
                assert res.ops_completed == 1

        assert len(mgr.list_plugins()) == 4
        mgr.unload("custom.fault_model_demo")
        assert len(mgr.list_plugins()) == 3

    cpp_dir = tmp_path / "cpp_plugin"
    c_toml, c_cmake, c_cpp = scaffold_cpp_plugin(
        cpp_dir,
        plugin_id="custom.cpp_sample",
        name="Custom Native Sample",
        kind="fault_model",
    )
    assert c_toml.is_file() and c_cmake.is_file() and c_cpp.is_file()
    cpp_manifest = load_plugin_manifest(c_toml)
    assert cpp_manifest.runtime == "cpp20"
