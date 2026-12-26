# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Tests for Phase 17 schemas, experiment profiles, Monte Carlo stats, and replay."""

from __future__ import annotations

import json
import math
from pathlib import Path
from typing import Any

import numpy as np
import pytest
from numpy.typing import NDArray

from kshar.campaigns import (
    MonteCarloConfig,
    export_replay_bundle,
    load_campaign,
    load_replay_bundle,
    normal_mean_ci95,
    replay_campaign,
    run_campaign,
    run_sweep_matrix,
    save_report_json,
    validate_report_payload,
    wilson_score_interval,
)
from kshar.exceptions import KsharTraceError, KsharValidationError
from kshar.ml import NumpyModelAdapter


def _forward_fn(params: dict[str, NDArray[Any]] | Any, inputs: NDArray[Any]) -> NDArray[Any]:
    hidden = np.maximum(0.0, inputs @ params["w1"] + params["b1"])
    logits: NDArray[Any] = hidden @ params["w2"] + params["b2"]
    return logits


def test_all_builtin_profiles_validate_and_execute(repo_root: Path, tmp_path: Path) -> None:
    profiles_dir = repo_root / "profiles"
    expected_profiles = (
        "baseline_verification.toml",
        "hardware_contention.toml",
        "ml_layer_sensitivity.toml",
        "sdc_monte_carlo.toml",
        "synthetic_anomalies.toml",
    )
    for filename in expected_profiles:
        spec = load_campaign(profiles_dir / filename)
        assert spec.schema_version == 1
        assert len(spec.config_digest_sha256) == 64

    base_res = run_campaign(profiles_dir / "baseline_verification.toml")
    assert base_res.status == "ok"
    assert len(base_res.stress_results) == 1
    assert base_res.stress_results[0].total_ops >= 2048

    stress_res = run_campaign(profiles_dir / "hardware_contention.toml")
    assert stress_res.status == "ok"
    assert stress_res.stress_results[0].kind == "false_sharing"
    assert stress_res.stress_results[0].threads_used == 2

    anomaly_res = run_campaign(profiles_dir / "synthetic_anomalies.toml")
    assert anomaly_res.status == "ok"
    assert len(anomaly_res.fault_reports) == 1
    assert anomaly_res.fault_reports[0].elements_mutated > 0

    mc_res = run_campaign(profiles_dir / "sdc_monte_carlo.toml")
    assert mc_res.status == "ok"
    assert len(mc_res.monte_carlo_summaries) == 1
    mc_sum = mc_res.monte_carlo_summaries[0]
    assert mc_sum.trials_executed == 16
    assert 0.0 <= mc_sum.non_finite_rate_ci95.lower <= mc_sum.non_finite_rate_ci95.upper <= 1.0

    report_file = save_report_json(mc_res, tmp_path / "mc_report.json")
    loaded_report = json.loads(report_file.read_text(encoding="utf-8"))
    validate_report_payload(loaded_report)


def test_ml_profile_and_deterministic_replay_bundle(repo_root: Path, tmp_path: Path) -> None:
    rng = np.random.default_rng(77)
    params: dict[str, NDArray[Any]] = {
        "w1": rng.normal(0.0, 0.8, size=(6, 12)).astype(np.float32),
        "b1": np.full(12, 2.0, dtype=np.float32),
        "w2": rng.normal(0.0, 0.4, size=(12, 4)).astype(np.float32),
        "b2": np.zeros(4, dtype=np.float32),
    }
    x = rng.normal(0.0, 1.0, size=(8, 6)).astype(np.float32)
    adapter = NumpyModelAdapter(params, _forward_fn, default_seed=42)

    ml_profile = repo_root / "profiles" / "ml_layer_sensitivity.toml"
    ml_res = run_campaign(ml_profile, model_adapter=adapter, model_inputs=x)
    assert ml_res.ml_report is not None
    assert ml_res.ml_report.total_trials == 24
    assert ml_res.ml_report.most_sensitive_target is not None

    bundle_path = export_replay_bundle(ml_res, tmp_path / "ml_replay.json")
    replay_check = replay_campaign(bundle_path, model_adapter=adapter, model_inputs=x)
    assert replay_check.matched is True
    assert replay_check.discrepancies == ()

    # Verify cryptographic tamper detection on replay bundles.
    raw_bundle = json.loads(bundle_path.read_text(encoding="utf-8"))
    raw_bundle["campaign_spec"]["reproducibility"]["campaign_seed"] = 999999
    tampered_path = tmp_path / "tampered_replay.json"
    tampered_path.write_text(json.dumps(raw_bundle), encoding="utf-8")
    with pytest.raises(KsharTraceError):
        load_replay_bundle(tampered_path)


def test_monte_carlo_statistics_matrix_and_validation() -> None:
    zero_ci = wilson_score_interval(0, 20)
    assert zero_ci.estimate == 0.0
    assert zero_ci.lower == 0.0
    assert 0.0 < zero_ci.upper < 0.25

    full_ci = wilson_score_interval(20, 20)
    assert full_ci.estimate == 1.0
    assert full_ci.upper == 1.0
    assert 0.75 < full_ci.lower < 1.0

    mean_ci = normal_mean_ci95([1.0, 2.0, 3.0, 4.0])
    assert math.isclose(mean_ci.estimate, 2.5, rel_tol=1e-12)
    assert mean_ci.lower < 2.5 < mean_ci.upper

    tensor = np.linspace(1.0, 16.0, 64, dtype=np.float32)
    orig = tensor.copy()
    cells = run_sweep_matrix(
        tensor,
        regions=("mantissa", "exponent"),
        target_counts=(1, 2),
        trials_per_cell=6,
        base_seed=1234,
    )
    assert len(cells) == 4
    assert all(cell.trials_executed == 6 for cell in cells)
    np.testing.assert_array_equal(tensor, orig)

    with pytest.raises(KsharValidationError):
        MonteCarloConfig(trials=4, min_trials=8)
    with pytest.raises(KsharValidationError):
        run_campaign({"schema_version": 1, "campaign": {"id": "bad", "name": "x", "mode": "fault"}})
