# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Verification tests for jitter, empirical Roofline, regression diff, and exporters."""

from __future__ import annotations

import copy
import csv
import json
import math
from pathlib import Path
from typing import Any

import numpy as np
import pytest
from numpy.typing import NDArray

from kshar.analytics import (
    RegressionThresholds,
    analyze_jitter,
    build_roofline_ceiling,
    ceiling_from_stress_records,
    compare_jitter_distributions,
    diff_reports,
    evaluate_roofline_point,
    export_csv_summary,
    export_json,
    export_markdown_summary,
    export_prometheus_metrics,
    format_diff_markdown,
    histogram_from_hdr_summary,
    sample_roofline_curve,
)
from kshar.campaigns import run_campaign
from kshar.exceptions import KsharValidationError
from kshar.ml import NumpyModelAdapter


def test_jitter_analysis_spikes_and_wasserstein() -> None:
    samples = [100.0, 102.0, 98.0, 101.0, 99.0, 103.0, 100.5, 950.0, 101.5]
    report = analyze_jitter(samples, mad_z_threshold=4.5)
    assert report.quantiles.count == 9
    assert report.quantiles.min_ns == 98.0
    assert report.quantiles.max_ns == 950.0
    assert report.spike_count == 1
    assert report.spike_indices == (7,)
    assert report.tail_amplification_p99_p50 > 5.0
    assert report.smoothed_rfc3550_jitter_ns > 0.0
    assert -1.0 <= report.lag1_autocorrelation <= 1.0

    # Zero-MAD fallback to Tukey fence should still isolate extreme tail spike.
    flat_with_spike = [50.0] * 12 + [55.0] * 4 + [500.0]
    flat_rep = analyze_jitter(flat_with_spike)
    assert flat_rep.spike_count >= 1
    assert 16 in flat_rep.spike_indices

    _, _, w_zero = compare_jitter_distributions([10.0, 20.0, 30.0], [10.0, 20.0, 30.0])
    assert math.isclose(w_zero, 0.0, abs_tol=1e-12)
    _, _, w_shift = compare_jitter_distributions([10.0, 20.0], [17.0, 27.0])
    assert math.isclose(w_shift, 7.0, rel_tol=1e-9)

    hdr_q = histogram_from_hdr_summary(
        {"total_count": 100, "min_value": 10, "p50": 50.0, "p95": 90.0, "p99": 120.0}
    )
    assert hdr_q.p50_ns == 50.0 and hdr_q.p99_ns == 120.0

    with pytest.raises(KsharValidationError):
        analyze_jitter([])
    with pytest.raises(KsharValidationError):
        analyze_jitter([10.0, math.nan])
    with pytest.raises(KsharValidationError):
        histogram_from_hdr_summary({"total_count": 0})


def test_empirical_roofline_from_stress_campaigns() -> None:
    simd_res = run_campaign(
        {
            "schema_version": 1,
            "campaign": {"id": "kshar.simd_smoke", "name": "SIMD", "mode": "stress"},
            "reproducibility": {"campaign_seed": 42},
            "stress": {
                "kind": "simd_throughput",
                "threads": 1,
                "duration_ms": 5,
                "max_iterations": 2048,
                "vector_elements": 1024,
            },
        }
    )
    bw_res = run_campaign(
        {
            "schema_version": 1,
            "campaign": {"id": "kshar.bw_smoke", "name": "BW", "mode": "stress"},
            "reproducibility": {"campaign_seed": 43},
            "stress": {
                "kind": "memory_bandwidth",
                "threads": 1,
                "duration_ms": 5,
                "max_iterations": 64,
                "working_set_bytes": 65536,
            },
        }
    )

    ceiling = ceiling_from_stress_records([*simd_res.stress_results, *bw_res.stress_results])
    assert ceiling.source == "empirical"
    assert ceiling.peak_compute_gflops > 0.0
    assert ceiling.peak_bandwidth_gbps > 0.0
    assert math.isclose(
        ceiling.ridge_point_flops_per_byte,
        ceiling.peak_compute_gflops / ceiling.peak_bandwidth_gbps,
        rel_tol=1e-9,
    )

    fixed = build_roofline_ceiling(peak_compute_gflops=200.0, peak_bandwidth_gbps=50.0)
    assert fixed.ridge_point_flops_per_byte == 4.0

    mem_pt = evaluate_roofline_point(
        fixed, name="axpy", flops=1e9, bytes_moved=1e9, elapsed_sec=0.05
    )
    assert mem_pt.regime == "memory_bound"
    assert math.isclose(mem_pt.theoretical_max_gflops, 50.0, rel_tol=1e-9)
    assert math.isclose(mem_pt.efficiency, 0.4, rel_tol=1e-9)

    comp_pt = evaluate_roofline_point(
        fixed, name="matmul", flops=16e9, bytes_moved=1e9, elapsed_sec=0.1
    )
    assert comp_pt.regime == "compute_bound"
    assert math.isclose(comp_pt.theoretical_max_gflops, 200.0, rel_tol=1e-9)

    curve = sample_roofline_curve(fixed, min_intensity=0.25, max_intensity=64.0, num_points=9)
    assert len(curve) == 9
    assert all(curve[i][0] < curve[i + 1][0] for i in range(len(curve) - 1))


def test_regression_diff_and_multi_format_exporters(repo_root: Path, tmp_path: Path) -> None:
    def _mlp_fwd(params: dict[str, NDArray[Any]] | Any, x: NDArray[Any]) -> NDArray[Any]:
        h = np.maximum(0.0, x @ params["w1"] + params["b1"])
        out: NDArray[Any] = h @ params["w2"]
        return out

    rng = np.random.default_rng(101)
    adapter = NumpyModelAdapter(
        {
            "w1": rng.normal(0.0, 0.5, size=(4, 8)).astype(np.float32),
            "b1": np.full(8, 2.0, dtype=np.float32),
            "w2": rng.normal(0.0, 0.25, size=(8, 3)).astype(np.float32),
        },
        _mlp_fwd,
        default_seed=11,
    )
    x = rng.normal(0.0, 1.0, size=(6, 4)).astype(np.float32)

    ml_res = run_campaign(
        repo_root / "profiles" / "ml_layer_sensitivity.toml",
        model_adapter=adapter,
        model_inputs=x,
    )
    base_doc = ml_res.to_report_dict()
    base_doc["stress_results"] = [
        {
            "kind": "false_sharing",
            "threads_used": 2,
            "total_ops": 10000,
            "elapsed_ns": 50000,
            "ops_per_sec": 2.0e8,
            "bytes_transferred": 80000,
            "gib_per_sec": 12.0,
        }
    ]

    same_diff = diff_reports(base_doc, base_doc)
    assert same_diff.passed is True
    assert same_diff.regressions == ()

    regressed_doc = copy.deepcopy(base_doc)
    regressed_doc["run_id"] = "candidate-regressed"
    regressed_doc["hdr_summary"]["p99"] = float(base_doc["hdr_summary"]["p99"]) * 2.5
    regressed_doc["stress_results"][0]["ops_per_sec"] = 1.0e8
    regressed_doc["ml_sensitivity"]["layers"][0]["non_finite_trial_rate"] = 0.5

    bad_diff = diff_reports(
        base_doc,
        regressed_doc,
        thresholds=RegressionThresholds(
            max_latency_p99_regression_ratio=0.20,
            max_throughput_drop_ratio=0.15,
            max_non_finite_rate_delta=0.0,
        ),
    )
    assert bad_diff.passed is False
    categories = {item.category for item in bad_diff.regressions}
    assert {"latency", "stress", "ml"} <= categories
    assert "FAIL" in format_diff_markdown(bad_diff)

    json_path = export_json(ml_res, tmp_path / "report.json")
    assert json_path.is_file()
    roundtrip_diff = diff_reports(json_path, base_doc)
    assert roundtrip_diff.passed is True

    csv_path = export_csv_summary(base_doc, tmp_path / "summary.csv")
    with csv_path.open("r", encoding="utf-8", newline="") as fh:
        csv_rows = list(csv.DictReader(fh))
    assert any(r["category"] == "hdr_latency" for r in csv_rows)
    assert any(r["category"] == "ml_sensitivity" for r in csv_rows)

    md_path = tmp_path / "report.md"
    md_text = export_markdown_summary(base_doc, md_path, diff=bad_diff)
    assert md_path.is_file()
    assert "ML Sensitivity Ranking" in md_text
    assert "REGRESSED" in md_text

    prom_text = export_prometheus_metrics(base_doc, prefix="kshar_test")
    assert "kshar_test_latency_ns" in prom_text
    assert "kshar_test_stress_ops_per_sec" in prom_text
    assert "kshar_test_ml_layer_sensitivity_score" in prom_text

    with pytest.raises(KsharValidationError):
        export_prometheus_metrics(base_doc, prefix="bad-prefix!")
    loaded_doc = json.loads(json_path.read_text(encoding="utf-8"))
    assert loaded_doc["campaign_id"] == ml_res.spec.campaign_id
