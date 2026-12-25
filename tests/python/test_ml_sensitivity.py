# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Unit and sensitivity-sweep tests for kshar.ml numerical metrics and adapters."""

from __future__ import annotations

import importlib.util
import math
from typing import Any

import numpy as np
import pytest
from numpy.typing import NDArray

from kshar.exceptions import KsharBufferError, KsharConfigError, KsharValidationError
from kshar.ml import (
    LayerSensitivityScanner,
    NumpyModelAdapter,
    OnnxModelAdapter,
    SensitivityScanConfig,
    TorchModelAdapter,
    compute_jensen_shannon_divergence,
    compute_numerical_drift,
    compute_softmax_kl_divergence,
    compute_topk_flip_rate,
    compute_ulp_distance,
    inspect_tensor_anomalies,
    scan_bit_region_sensitivity,
    scan_model_sensitivity,
    stable_log_softmax,
)


def _mlp_forward(params: dict[str, NDArray[Any]] | Any, inputs: NDArray[Any]) -> NDArray[Any]:
    hidden = np.maximum(0.0, inputs @ params["w1"] + params["b1"])
    logits: NDArray[Any] = hidden @ params["w2"] + params["b2"]
    return logits


def _build_demo_params(seed: int = 12345) -> dict[str, NDArray[Any]]:
    rng = np.random.default_rng(seed)
    return {
        "w1": rng.normal(0.0, 1.5, size=(8, 16)).astype(np.float32),
        "b1": np.full(16, 4.0, dtype=np.float32),
        "w2": rng.normal(0.0, 0.25, size=(16, 4)).astype(np.float32),
        "b2": np.zeros(4, dtype=np.float32),
    }


def test_inspect_tensor_anomalies_and_ulp_distance() -> None:
    arr = np.array(
        [0.0, -0.0, 1.0, 1e-40, np.nan, np.inf, -np.inf],
        dtype=np.float32,
    )
    stats = inspect_tensor_anomalies(arr)
    assert stats.total_elements == 7
    assert stats.nan_count == 1
    assert stats.pos_inf_count == 1
    assert stats.neg_inf_count == 1
    assert stats.finite_count == 4
    assert stats.subnormal_count == 1
    assert stats.zero_count == 2
    assert math.isclose(stats.non_finite_ratio, 3.0 / 7.0, rel_tol=1e-9)

    neg_zero = np.array([-0.0], dtype=np.float32)
    pos_zero = np.array([0.0], dtype=np.float32)
    assert int(compute_ulp_distance(neg_zero, pos_zero)[0]) == 0

    one = np.array([1.0], dtype=np.float32)
    next_one = np.array([np.nextafter(np.float32(1.0), np.float32(2.0))], dtype=np.float32)
    assert int(compute_ulp_distance(one, next_one)[0]) == 1

    min_sub = np.nextafter(np.float32(0.0), np.float32(1.0))
    ulp_cross = compute_ulp_distance(
        np.array([-min_sub], dtype=np.float32),
        np.array([min_sub], dtype=np.float32),
    )
    assert int(ulp_cross[0]) == 2

    nan_pair = compute_ulp_distance(
        np.array([np.nan], dtype=np.float32),
        np.array([1.0], dtype=np.float32),
    )
    assert int(nan_pair[0]) == 0xFFFFFFFFFFFFFFFF


def test_numerical_drift_and_logit_divergences() -> None:
    base = np.array([[1000.0, 1001.0, 999.0], [1.0, 2.0, 3.0]], dtype=np.float64)
    same = base.copy()

    drift_same = compute_numerical_drift(base, same)
    assert drift_same.bit_exact is True
    assert drift_same.l2_error == 0.0
    assert drift_same.relative_l2 == 0.0
    assert drift_same.cosine_similarity == 1.0
    assert drift_same.max_ulp_distance == 0

    log_probs = stable_log_softmax(base, axis=-1)
    assert np.all(np.isfinite(log_probs))
    assert math.isclose(compute_softmax_kl_divergence(base, same), 0.0, abs_tol=1e-12)
    assert math.isclose(compute_jensen_shannon_divergence(base, same), 0.0, abs_tol=1e-12)
    assert compute_topk_flip_rate(base, same, k=1) == 0.0

    perturbed = np.array([[999.0, 1000.0, 1002.0], [1.0, 2.0, 3.0]], dtype=np.float64)
    drift_diff = compute_numerical_drift(base, perturbed)
    assert drift_diff.bit_exact is False
    assert drift_diff.l2_error > 0.0
    assert drift_diff.new_non_finite_count == 0

    kl = compute_softmax_kl_divergence(base, perturbed)
    js = compute_jensen_shannon_divergence(base, perturbed)
    assert kl > 0.0
    assert 0.0 < js <= math.log(2.0) + 1e-12
    assert math.isclose(compute_topk_flip_rate(base, perturbed, k=1), 0.5, rel_tol=1e-9)
    assert math.isclose(compute_topk_flip_rate(base, perturbed, k=2), 0.5, rel_tol=1e-9)

    with_nan = perturbed.copy()
    with_nan[0, 1] = np.nan
    assert math.isnan(compute_softmax_kl_divergence(base, with_nan))
    assert math.isclose(compute_topk_flip_rate(base, with_nan, k=1), 0.5, rel_tol=1e-9)


def test_numpy_adapter_snapshot_restore_and_readonly_guard() -> None:
    params = _build_demo_params()
    x = np.linspace(-1.0, 1.0, 32, dtype=np.float32).reshape(4, 8)
    adapter = NumpyModelAdapter(params, _mlp_forward, default_seed=2026)

    baseline = adapter.forward(x)
    assert adapter.backend_name == "numpy"
    target_names = [spec.name for spec in adapter.list_targets()]
    assert target_names == ["w1", "b1", "w2", "b2"]

    with adapter as ctx:
        outcome, drift = ctx.evaluate_fault(
            x,
            "w1",
            region="exponent",
            target_count=4,
            seed=99,
            baseline_output=baseline,
        )
        assert outcome.elements_mutated == 4
        assert outcome.bits_flipped == 4
        assert not drift.bit_exact
        assert drift.new_non_finite_count > 0 or drift.max_ulp_distance > 0

        # Explicitly mutate outside evaluate_fault and verify __exit__ restores everything.
        ctx.inject_bitflips("w2", region="sign", target_count=6, seed=77)
        assert not np.array_equal(ctx.forward(x), baseline)

    np.testing.assert_array_equal(adapter.forward(x), baseline)

    ro = np.ones((2, 2), dtype=np.float32)
    ro.setflags(write=False)
    with pytest.raises(KsharBufferError):
        NumpyModelAdapter({"ro": ro}, _mlp_forward, copy_inputs=False)


def test_layer_sensitivity_scanner_determinism_and_region_profile(
    deterministic_seed: int,
) -> None:
    params = _build_demo_params(seed=777)
    x = np.random.default_rng(17).normal(0.0, 1.0, size=(12, 8)).astype(np.float32)
    adapter = NumpyModelAdapter(params, _mlp_forward, default_seed=deterministic_seed)
    baseline = adapter.forward(x)

    cfg = SensitivityScanConfig(
        region="exponent",
        target_count=2,
        trials_per_target=8,
        base_seed=deterministic_seed,
        kl_axis=-1,
        topk=1,
    )
    scanner = LayerSensitivityScanner(cfg)
    rep1 = scanner.scan(adapter, x, target_names=["w1", "w2"])
    rep2 = scan_model_sensitivity(adapter, x, config=cfg, target_names=["w1", "w2"])

    assert rep1.total_trials == 16
    assert len(rep1.layers) == 2
    assert rep1.layers[0].rank == 1
    assert rep1.layers[1].rank == 2
    assert rep1.layers[0].sensitivity_score >= rep1.layers[1].sensitivity_score
    assert rep1.most_sensitive_target == rep2.most_sensitive_target
    assert math.isclose(
        rep1.layers[0].sensitivity_score,
        rep2.layers[0].sensitivity_score,
        rel_tol=1e-12,
    )
    # Clean restoration after full scan.
    np.testing.assert_array_equal(adapter.forward(x), baseline)

    region_stats = scan_bit_region_sensitivity(
        adapter,
        x,
        "w1",
        regions=("mantissa", "exponent"),
        trials_per_region=8,
        target_count=2,
        base_seed=deterministic_seed,
    )
    assert set(region_stats.keys()) == {"mantissa", "exponent"}
    exp_summary = region_stats["exponent"]
    mant_summary = region_stats["mantissa"]
    assert exp_summary.sensitivity_score >= mant_summary.sensitivity_score
    np.testing.assert_array_equal(adapter.forward(x), baseline)

    with pytest.raises(KsharValidationError):
        SensitivityScanConfig(trials_per_target=0)


def test_optional_adapter_dependency_guards() -> None:
    if importlib.util.find_spec("torch") is None:
        with pytest.raises(KsharConfigError):
            TorchModelAdapter(object())
    if importlib.util.find_spec("onnxruntime") is None:
        with pytest.raises(KsharConfigError):
            OnnxModelAdapter(object())


@pytest.mark.ml_optional
def test_torch_adapter_sensitivity_when_available(deterministic_seed: int) -> None:
    torch = pytest.importorskip("torch")
    torch.manual_seed(42)
    model = torch.nn.Sequential(
        torch.nn.Linear(6, 10),
        torch.nn.ReLU(),
        torch.nn.Linear(10, 3),
    )
    x = torch.randn(5, 6, dtype=torch.float32)

    adapter = TorchModelAdapter(model, default_seed=deterministic_seed)
    baseline = adapter.forward(x)
    report = scan_model_sensitivity(
        adapter,
        x,
        config=SensitivityScanConfig(
            region="exponent",
            target_count=1,
            trials_per_target=4,
            base_seed=deterministic_seed,
        ),
    )
    assert report.backend_name == "torch"
    assert report.total_trials == 16
    np.testing.assert_allclose(adapter.forward(x), baseline, atol=0.0, rtol=0.0)
