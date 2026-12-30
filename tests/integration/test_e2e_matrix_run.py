# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Full-stack E2E matrix integration tests across native core, SDK, CLI, server, and UI."""

from __future__ import annotations

import json
import urllib.request
from pathlib import Path
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import core_available
from kshar.analytics import (
    RegressionThresholds,
    analyze_jitter,
    ceiling_from_stress_records,
    diff_reports,
    evaluate_roofline_point,
    export_csv_summary,
    export_json,
    export_markdown_summary,
    export_prometheus_metrics,
    format_diff_markdown,
)
from kshar.api import KsharClient, create_server
from kshar.campaigns import (
    export_replay_bundle,
    replay_campaign,
    run_campaign,
    run_sweep_matrix,
    save_report_json,
)
from kshar.cli import main as cli_main
from kshar.frontend import build_static_report_html, render_report_dashboard, write_static_report
from kshar.frontend.tui import TuiMonitorApp, inspect_report_diff, render_live_dashboard
from kshar.ml import LayerSensitivityScanner, NumpyModelAdapter, SensitivityScanConfig

_ROOT = Path(__file__).resolve().parent.parent.parent


def _mlp_forward(params: dict[str, NDArray[Any]], x: NDArray[Any]) -> NDArray[Any]:
    h = np.maximum(0.0, x @ params["w1"] + params["b1"])
    logits: NDArray[Any] = h @ params["w2"] + params["b2"]
    return logits


def _http_json(url: str, *, payload: dict[str, Any] | None = None) -> dict[str, Any]:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json"} if payload is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers)
    with urllib.request.urlopen(req, timeout=10) as resp:
        loaded: dict[str, Any] = json.loads(resp.read().decode("utf-8"))
        return loaded


def test_e2e_sdk_plugins_and_model_matrix() -> None:
    plugin_dir = _ROOT / "plugins" / "python"
    with KsharClient(plugin_dirs=[plugin_dir]) as client:
        health = client.health()
        info = client.system_info()
        assert health.core_abi_version == 1
        assert info.logical_cores >= 1
        if core_available():
            assert health.status == "ok"

        for dtype in (np.float64, np.float32, np.float16, np.int32):
            arr = np.arange(1, 65, dtype=dtype)
            outcome, _drift = client.inject_array(
                arr,
                region="exponent" if dtype != np.int32 else "any",
                target_count=2,
                seed=9001,
                target_name=f"tensor_{dtype.__name__}",
            )
            assert outcome.total_elements == 64
            assert outcome.elements_mutated >= 1

        kv_buf = np.ones((2, 4, 8, 8), dtype=np.float32)
        plug_res = client.plugins.execute_fault(
            "voxion.kv_cache_perturbation",
            kv_buf,
            seed=4242,
            params={"channel_index": 0},
        )
        assert plug_res.bytes_touched > 0

        rng = np.random.default_rng(77)
        params = {
            "w1": rng.standard_normal((8, 16), dtype=np.float32) * 0.2,
            "b1": np.zeros(16, dtype=np.float32),
            "w2": rng.standard_normal((16, 4), dtype=np.float32) * 0.2,
            "b2": np.zeros(4, dtype=np.float32),
        }
        inputs = rng.standard_normal((6, 8), dtype=np.float32)
        adapter = NumpyModelAdapter(params, _mlp_forward)
        scanner = LayerSensitivityScanner(
            SensitivityScanConfig(
                trials_per_layer=2,
                region="exponent",
                target_count=1,
                base_seed=5150,
            )
        )
        scan_report = scanner.scan(adapter, inputs)
        assert len(scan_report.layers) == 4
        assert scan_report.most_sensitive_target in params


def test_e2e_campaign_matrix_replay_and_exports(tmp_path: Path) -> None:
    sample_tensor = np.linspace(-2.0, 2.0, 128, dtype=np.float32)
    matrix = run_sweep_matrix(
        sample_tensor,
        regions=("exponent", "mantissa"),
        target_counts=(1, 2),
        trials_per_cell=4,
        base_seed=12345,
        target_name="e2e_matrix_tensor",
    )
    assert len(matrix) == 4
    assert all(cell.trials_executed == 4 for cell in matrix)

    baseline = run_campaign(_ROOT / "profiles" / "baseline_verification.toml", run_id="e2e-base")
    candidate = run_campaign(_ROOT / "profiles" / "baseline_verification.toml", run_id="e2e-cand")
    assert baseline.status == "ok" and candidate.status == "ok"

    bundle_path = export_replay_bundle(baseline, tmp_path / "baseline.replay.json")
    replay_res = replay_campaign(bundle_path)
    assert replay_res.matched is True
    assert replay_res.discrepancies == ()

    base_doc = baseline.to_report_dict()
    diff_res = diff_reports(
        base_doc,
        candidate.to_report_dict(),
        thresholds=RegressionThresholds(
            max_latency_p99_regression_ratio=2.0,
            max_throughput_drop_ratio=0.95,
            max_bandwidth_drop_ratio=0.95,
        ),
    )
    assert isinstance(format_diff_markdown(diff_res), str)

    jitter = analyze_jitter([11.0, 12.5, 11.8, 12.0, 44.0, 11.9, 12.1])
    assert jitter.spike_count >= 1

    ceiling = ceiling_from_stress_records(base_doc["stress_results"])
    assert ceiling is not None
    pt = evaluate_roofline_point(
        name="e2e_kernel",
        flops=1e7,
        bytes_moved=2e7,
        elapsed_sec=0.001,
        ceiling=ceiling,
    )
    assert pt.attained_gflops > 0.0

    json_out = export_json(baseline, tmp_path / "artifacts" / "report.json")
    csv_out = export_csv_summary(baseline, tmp_path / "artifacts" / "metrics.csv")
    md_path = tmp_path / "artifacts" / "summary.md"
    md_text = export_markdown_summary(baseline, md_path, diff=diff_res)
    prom_text = export_prometheus_metrics(baseline, tmp_path / "artifacts" / "metrics.prom")

    assert json_out.is_file()
    assert csv_out.is_file() and "stress" in csv_out.read_text(encoding="utf-8")
    assert "e2e-base" in md_text
    assert "kshar_" in prom_text


def test_e2e_server_frontend_and_cli_matrix(tmp_path: Path) -> None:
    rng = np.random.default_rng(19)
    params = {
        "w1": rng.standard_normal((4, 6), dtype=np.float32) * 0.2,
        "b1": np.zeros(6, dtype=np.float32),
        "w2": rng.standard_normal((6, 3), dtype=np.float32) * 0.2,
        "b2": np.zeros(3, dtype=np.float32),
    }
    adapter = NumpyModelAdapter(params, _mlp_forward)
    inputs = rng.standard_normal((4, 4), dtype=np.float32)

    ml_res = run_campaign(
        _ROOT / "profiles" / "ml_layer_sensitivity.toml",
        model_adapter=adapter,
        model_inputs=inputs,
        run_id="e2e-ml-01",
    )
    rep_path = save_report_json(ml_res, tmp_path / "ml_campaign.json")
    rep_doc = json.loads(rep_path.read_text(encoding="utf-8"))

    with KsharClient() as client, create_server(client=client, port=0) as srv:
        health = _http_json(f"{srv.base_url}/health")
        sys_info = _http_json(f"{srv.base_url}/system")
        assert health["core_abi_version"] == 1
        assert sys_info["logical_cores"] >= 1

        fault_resp = _http_json(
            f"{srv.base_url}/fault",
            payload={"shape": [32], "dtype": "float32", "region": "exponent", "target_count": 2},
        )
        assert fault_resp["elements_mutated"] == 2

        stress_resp = _http_json(
            f"{srv.base_url}/stress",
            payload={"kind": "simd_throughput", "threads": 1, "max_iterations": 1024},
        )
        assert stress_resp["total_ops"] >= 1024

        events = _http_json(f"{srv.base_url}/telemetry/events?limit=8")
        assert len(events["events"]) >= 2

        live_frame = render_live_dashboard(
            client,
            event_hub=srv.hub,
            last_report=rep_doc,
            ascii_only=True,
        )
        assert "KSHAR LIVE TELEMETRY MONITOR" in live_frame
        assert ml_res.spec.campaign_id in live_frame

    dash_txt = render_report_dashboard(rep_doc, ascii_only=True)
    assert ml_res.spec.campaign_id in dash_txt
    assert "ML SENSITIVITY RANKING" in dash_txt
    assert "PASS" in inspect_report_diff(rep_doc, rep_doc)

    app = TuiMonitorApp(report=rep_doc, ascii_only=True)
    assert "KSHAR TELEMETRY DASHBOARD" in app.run_once()

    html_doc = build_static_report_html(rep_doc, diff_against=rep_doc)
    assert "<!DOCTYPE html>" in html_doc
    assert "<script" not in html_doc.lower()
    assert "#131314" in html_doc
    assert "<svg " in html_doc

    out_html = write_static_report(rep_doc, tmp_path / "web" / "e2e.html")
    assert out_html.is_file()

    assert cli_main(["ui", "--report", str(rep_path)]) == 0
    assert cli_main(["diff", str(rep_path), str(rep_path)]) == 0
