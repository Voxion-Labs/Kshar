# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Unit and policy tests for Kshar TUI dashboards and Zero-JS static HTML/SVG reports."""

from __future__ import annotations

import io
from pathlib import Path
from typing import Any

from kshar.analytics import build_roofline_ceiling, evaluate_roofline_point
from kshar.api.schemas import TelemetryEventPayload
from kshar.api.sdk import KsharClient
from kshar.api.server import TelemetryEventHub
from kshar.frontend.report_web import (
    StaticReportConfig,
    build_static_report_html,
    render_svg_drift_heatmap,
    render_svg_empty_state,
    render_svg_latency_histogram,
    render_svg_roofline_plot,
    render_svg_sensitivity_bars,
    write_static_report,
)
from kshar.frontend.tui import (
    VALID_INSPECTOR_SECTIONS,
    TuiMonitorApp,
    inspect_events_panel,
    inspect_jitter_panel,
    inspect_report_detail,
    inspect_report_diff,
    render_live_dashboard,
    render_report_dashboard,
)


def _sample_report(run_id: str = "run-baseline-223") -> dict[str, Any]:
    return {
        "schema_version": 1,
        "run_id": run_id,
        "campaign_id": "kshar.svg.test_suite",
        "seed": 1337,
        "started_at_utc": "2026-12-30T12:00:00Z",
        "config_digest_sha256": "c" * 64,
        "environment": {
            "os": "Linux",
            "arch": "x86_64",
            "cpu_model": "Benchmark CPU",
            "physical_cores": 8,
            "logical_cpus": 16,
            "l1_kb": 32,
            "l2_kb": 512,
            "l3_kb": 16384,
            "isa_features": ["avx2", "fma"],
        },
        "hdr_summary": {
            "total_count": 250,
            "min_value": 12.5,
            "mean": 31.2,
            "p50": 24.0,
            "p90": 42.0,
            "p95": 55.0,
            "p99": 88.0,
            "p99_9": 120.0,
            "max_value": 145.0,
        },
        "stress_results": [
            {
                "kind": "memory_bandwidth",
                "threads": 4,
                "total_ops": 4_000_000,
                "elapsed_ns": 20_000_000,
                "ops_per_sec": 2e8,
                "gib_per_sec": 48.5,
            }
        ],
        "fault_reports": [
            {
                "target_name": "fc1.weight",
                "dtype": "float32",
                "total_elements": 2048,
                "elements_mutated": 8,
                "bits_flipped": 8,
                "nan_inf_induced": 0,
                "subnormals_induced": 2,
            }
        ],
        "ml_results": [
            {
                "target_name": "fc1.weight",
                "sensitivity_score": 0.82,
                "mean_relative_l2": 0.14,
                "min_cosine_similarity": 0.96,
                "non_finite_rate": 0.0,
            },
            {
                "target_name": "fc2.weight",
                "sensitivity_score": 0.18,
                "mean_relative_l2": 0.02,
                "min_cosine_similarity": 0.998,
                "non_finite_rate": 0.0,
            },
        ],
    }


def test_svg_latency_histogram_and_empty_states() -> None:
    empty_svg = render_svg_empty_state("Nothing here", title="Empty Test")
    assert empty_svg.startswith("<svg ")
    assert "Nothing here" in empty_svg
    assert "<script" not in empty_svg.lower()

    raw_svg = render_svg_latency_histogram([10.0, 12.0, 11.0, 14.0, 40.0])
    assert "<rect " in raw_svg
    assert "tail99=" in raw_svg
    assert "<script" not in raw_svg.lower()

    hdr_svg = render_svg_latency_histogram(_sample_report()["hdr_summary"])
    assert "n=250" in hdr_svg
    assert "<title>p99:" in hdr_svg

    zero_svg = render_svg_latency_histogram({"total_count": 0})
    assert "No HDR latency samples recorded" in zero_svg


def test_svg_roofline_sensitivity_and_heatmap() -> None:
    assert "No stress or topology ceiling" in render_svg_roofline_plot(None)

    ceiling = build_roofline_ceiling(peak_compute_gflops=128.0, peak_bandwidth_gbps=48.0)
    pt_mem = evaluate_roofline_point(
        name="stream_triad",
        flops=1e7,
        bytes_moved=4e7,
        elapsed_sec=0.001,
        ceiling=ceiling,
    )
    pt_cmp = evaluate_roofline_point(
        name="gemm_kernel",
        flops=8e8,
        bytes_moved=1e7,
        elapsed_sec=0.01,
        ceiling=ceiling,
    )
    roof_svg = render_svg_roofline_plot(ceiling, [pt_mem, pt_cmp])
    assert "<polyline " in roof_svg
    assert "stream_triad" in roof_svg
    assert "gemm_kernel" in roof_svg

    ml_rows = _sample_report()["ml_results"]
    bars_svg = render_svg_sensitivity_bars(ml_rows)
    assert bars_svg.index("fc1.weight") < bars_svg.index("fc2.weight")
    heat_svg = render_svg_drift_heatmap(ml_rows)
    assert "0.8200" in heat_svg
    assert "<script" not in (roof_svg + bars_svg + heat_svg).lower()


def test_static_html_report_templates_escaping_and_write(tmp_path: Path) -> None:
    base = _sample_report("run-base")
    cand = _sample_report("run-cand")
    cand["campaign_id"] = '<script>alert("xss")</script>'
    cand["ml_results"][0]["sensitivity_score"] = 1.65

    cfg = StaticReportConfig(title="Kshar CI Report", max_layers=8, include_heatmap=True)
    html_out = build_static_report_html(cand, diff_against=base, config=cfg)

    assert "<!DOCTYPE html>" in html_out
    assert "#131314" in html_out
    assert "JetBrains Mono" in html_out
    assert "<script" not in html_out.lower()
    assert "&lt;script&gt;alert(&quot;xss&quot;)&lt;/script&gt;" in html_out
    assert "Regression Diff" in html_out
    assert "Kshar Static Report Builder" in html_out
    assert "Kshar v" in html_out
    assert 'class="brand-logo"' in html_out
    assert "data:image/jpeg;base64," in html_out
    assert "{{" not in html_out
    assert "}}" not in html_out
    assert html_out.count("<svg ") >= 4

    out_file = write_static_report(base, tmp_path / "nested" / "report.html")
    assert out_file.is_file()
    content = out_file.read_text(encoding="utf-8")
    assert "kshar.svg.test_suite" in content
    assert "<script" not in content.lower()


def test_tui_dashboard_and_inspector_integration() -> None:
    report = _sample_report()
    dash = render_report_dashboard(report, width=92, ascii_only=True)
    assert "kshar.svg.test_suite" in dash
    assert "fc1.weight" in dash

    for section in VALID_INSPECTOR_SECTIONS:
        assert inspect_report_detail(report, section=section, width=92)

    assert "Tail Amp" in inspect_jitter_panel([10.0, 11.0, 12.0, 40.0])
    assert "HDR summary" in inspect_jitter_panel(report["hdr_summary"])

    cand = _sample_report("run-cand")
    diff_panel = inspect_report_diff(report, cand)
    assert "PASS" in diff_panel

    hub = TelemetryEventHub()
    ev = hub.publish(kind="stress", severity="info", value=48.5, payload={"kernel": "bw"})
    assert isinstance(ev, TelemetryEventPayload)
    ev_panel = inspect_events_panel(hub.snapshot(limit=4))
    assert "stress" in ev_panel

    with KsharClient(plugin_dirs=()) as client:
        live = render_live_dashboard(client, event_hub=hub, last_report=report)
        assert "KSHAR LIVE TELEMETRY MONITOR" in live

    app = TuiMonitorApp(report=report, ascii_only=True)
    stream = io.StringIO()
    assert app.run_loop(interval_sec=0.0, max_frames=2, stream=stream) == 2
    assert app.frames_rendered == 2
