# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Pure-Python TUI dashboard snapshots and multi-panel telemetry rendering."""

from __future__ import annotations

import math
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from typing import Any

from kshar.analytics.diff import ReportInput, normalize_report_input
from kshar.analytics.roofline import RooflineCeiling, ceiling_from_stress_records
from kshar.api.schemas import TelemetryEventPayload
from kshar.api.sdk import KsharClient
from kshar.api.server import TelemetryEventHub
from kshar.frontend.tui.widgets import (
    ANSI_CYAN,
    ANSI_GREEN,
    ANSI_RED,
    ANSI_YELLOW,
    render_box,
    render_data_table,
    render_key_value_table,
    render_progress_bar,
    render_sparkline,
    style_text,
)


@dataclass(frozen=True, slots=True)
class DashboardSnapshot:
    """Normalized report data projected into structured TUI panel tables."""

    campaign_id: str
    run_id: str
    seed: int
    started_at_utc: str
    config_digest_sha256: str
    status: str
    environment: dict[str, Any]
    hdr_summary: dict[str, Any]
    stress_results: tuple[dict[str, Any], ...]
    fault_reports: tuple[dict[str, Any], ...]
    ml_results: tuple[dict[str, Any], ...]
    roofline: RooflineCeiling | None


def coerce_hdr_numeric_map(raw: Mapping[str, Any]) -> dict[str, int | float]:
    """Extract finite numeric entries (excluding booleans) from an HDR mapping."""
    out: dict[str, int | float] = {}
    for key, val in raw.items():
        is_int = isinstance(val, int) and not isinstance(val, bool)
        is_fin_float = isinstance(val, float) and math.isfinite(val)
        if is_int or is_fin_float:
            out[str(key)] = val
    return out


def _as_dict_tuple(raw: Any) -> tuple[dict[str, Any], ...]:
    if not isinstance(raw, Sequence) or isinstance(raw, (str, bytes)):
        return ()
    return tuple(dict(item) for item in raw if isinstance(item, Mapping))


def _to_finite_float(value: Any) -> float | None:
    if value is None:
        return None
    try:
        num = float(value)
    except (TypeError, ValueError):
        return None
    return num if math.isfinite(num) else None


def _fmt_float(value: Any, *, precision: int = 2, suffix: str = "") -> str:
    num = _to_finite_float(value)
    if num is None:
        return "n/a"
    return f"{num:,.{precision}f}{suffix}"


def _fmt_int(value: Any) -> str:
    if value is None:
        return "n/a"
    try:
        return f"{int(value):,}"
    except (TypeError, ValueError):
        return "n/a"


def _format_isa_features(isa: Any) -> str:
    if isinstance(isa, Sequence) and not isinstance(isa, (str, bytes)):
        return ", ".join(str(x) for x in isa)
    return str(isa or "n/a")


def _extract_ml_rows(doc: Mapping[str, Any]) -> tuple[dict[str, Any], ...]:
    rows = _as_dict_tuple(doc.get("ml_results"))
    if not rows:
        ml_sens = doc.get("ml_sensitivity")
        if isinstance(ml_sens, Mapping):
            rows = _as_dict_tuple(ml_sens.get("layers"))
    normalized: list[dict[str, Any]] = []
    for row in rows:
        item = dict(row)
        if "non_finite_rate" not in item and "non_finite_trial_rate" in item:
            item["non_finite_rate"] = item["non_finite_trial_rate"]
        normalized.append(item)
    return tuple(normalized)


def build_dashboard_snapshot(report: ReportInput) -> DashboardSnapshot:
    """Parse any ``ReportInput`` into a typed ``DashboardSnapshot``."""
    doc = normalize_report_input(report)
    env_raw = doc.get("environment")
    hdr_raw = doc.get("hdr_summary")
    stress_items = _as_dict_tuple(doc.get("stress_results"))
    roofline = ceiling_from_stress_records(stress_items) if stress_items else None
    raw_seed = doc.get("seed", 0)
    seed_val = int(raw_seed) if isinstance(raw_seed, (int, float)) else 0
    started = str(doc.get("started_at_utc") or doc.get("created_utc") or "unknown")
    return DashboardSnapshot(
        campaign_id=str(doc.get("campaign_id") or "kshar.campaign"),
        run_id=str(doc.get("run_id") or "unknown"),
        seed=seed_val,
        started_at_utc=started,
        config_digest_sha256=str(doc.get("config_digest_sha256") or ""),
        status=str(doc.get("status") or "completed"),
        environment=dict(env_raw) if isinstance(env_raw, Mapping) else {},
        hdr_summary=dict(hdr_raw) if isinstance(hdr_raw, Mapping) else {},
        stress_results=stress_items,
        fault_reports=_as_dict_tuple(doc.get("fault_reports")),
        ml_results=_extract_ml_rows(doc),
        roofline=roofline,
    )


def render_overview_panel(
    snap: DashboardSnapshot,
    *,
    width: int,
    color: bool,
    ascii_only: bool,
) -> str:
    """Render overview metadata panel for a ``DashboardSnapshot``."""
    digest_short = snap.config_digest_sha256[:16] if snap.config_digest_sha256 else "n/a"
    status_upper = snap.status.upper()
    tone = ANSI_GREEN if "FAIL" not in status_upper and "ERR" not in status_upper else ANSI_RED
    status_txt = style_text(status_upper, tone, color=color)
    comp_summary = (
        f"stress={len(snap.stress_results)}  faults={len(snap.fault_reports)}  "
        f"ml={len(snap.ml_results)}"
    )
    rows: list[tuple[str, str]] = [
        ("Campaign ID", snap.campaign_id),
        ("Run ID", snap.run_id),
        ("Status", status_txt),
        ("Seed", str(snap.seed)),
        ("Started (UTC)", snap.started_at_utc),
        ("Config Digest", digest_short),
        ("Components", comp_summary),
    ]
    lines = render_key_value_table(rows, width=width - 4, key_width=18)
    title = "KSHAR TELEMETRY DASHBOARD"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def render_environment_panel(
    snap: DashboardSnapshot,
    *,
    width: int,
    color: bool,
    ascii_only: bool,
) -> str:
    """Render host environment and cache topology panel."""
    env = snap.environment
    isa_text = _format_isa_features(env.get("isa_features"))
    cores_txt = f"{env.get('physical_cores', 'n/a')} cores / {env.get('logical_cpus', 'n/a')} thr"
    caches_txt = (
        f"{env.get('l1_kb', 'n/a')} / {env.get('l2_kb', 'n/a')} / {env.get('l3_kb', 'n/a')} KB"
    )
    rows = [
        ("Host / OS", f"{env.get('os', 'n/a')} ({env.get('arch', 'n/a')})"),
        ("CPU Model", str(env.get("cpu_model", "n/a"))),
        ("Cores / Threads", cores_txt),
        ("Caches (L1/L2/L3)", caches_txt),
        ("ISA Features", isa_text),
    ]
    lines = render_key_value_table(rows, width=width - 4, key_width=20)
    title = "ENVIRONMENT & TOPOLOGY"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def render_hdr_panel(snap: DashboardSnapshot, *, width: int, color: bool, ascii_only: bool) -> str:
    """Render HDR latency quantile panel."""
    hdr = snap.hdr_summary
    quantiles: list[float] = []
    for key in ("min_value", "p50", "p90", "p95", "p99", "p99_9", "max_value"):
        val = _to_finite_float(hdr.get(key))
        if val is not None:
            quantiles.append(val)
    rows: list[tuple[str, str]] = [
        ("Samples", _fmt_int(hdr.get("total_count", hdr.get("count")))),
        ("Min / Mean (ns)", f"{_fmt_float(hdr.get('min_value'))} / {_fmt_float(hdr.get('mean'))}"),
        ("p50 / p95 (ns)", f"{_fmt_float(hdr.get('p50'))} / {_fmt_float(hdr.get('p95'))}"),
        ("p99 / p99.9 (ns)", f"{_fmt_float(hdr.get('p99'))} / {_fmt_float(hdr.get('p99_9'))}"),
        ("Max (ns)", _fmt_float(hdr.get("max_value"))),
        ("Quantile Curve", render_sparkline(quantiles, width=28, ascii_only=ascii_only)),
    ]
    lines = render_key_value_table(rows, width=width - 4, key_width=20)
    title = "LATENCY & JITTER TELEMETRY"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def render_stress_panel(
    snap: DashboardSnapshot,
    *,
    width: int,
    color: bool,
    ascii_only: bool,
) -> str:
    """Render hardware-stress throughput and Roofline ceiling panel."""
    headers = ["Kernel", "Threads", "Ops/s", "Bandwidth (GiB/s)", "Elapsed (ms)"]
    rows: list[list[str]] = []
    for item in snap.stress_results:
        elapsed_ms = float(item.get("elapsed_ns", 0.0)) / 1_000_000.0
        rows.append(
            [
                str(item.get("kind", "stress")),
                str(item.get("threads", item.get("threads_used", 1))),
                _fmt_float(item.get("ops_per_sec"), precision=0),
                _fmt_float(item.get("gib_per_sec"), precision=2),
                f"{elapsed_ms:.2f}",
            ]
        )
    lines = render_data_table(
        headers,
        rows,
        max_width=width - 4,
        align_right=[False, True, True, True, True],
        ascii_only=ascii_only,
    )
    if snap.roofline is not None:
        lines.append("")
        lines.append(
            f"Estimated Ceiling: {snap.roofline.peak_compute_gflops:.1f} GFLOP/s, "
            f"{snap.roofline.peak_bandwidth_gbps:.2f} GB/s "
            f"(ridge={snap.roofline.ridge_point_flops_per_byte:.2f} FLOP/B)"
        )
    title = "STRESS & ROOFLINE THROUGHPUT"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def render_fault_panel(
    snap: DashboardSnapshot,
    *,
    width: int,
    color: bool,
    ascii_only: bool,
) -> str:
    """Render tensor fault-injection summary panel."""
    headers = ["Target", "DType", "Elements", "Mutated", "Bits", "NaN/Inf", "Subnormal"]
    rows = [
        [
            str(item.get("target_name", "tensor")),
            str(item.get("dtype", "float32")),
            _fmt_int(item.get("total_elements")),
            _fmt_int(item.get("elements_mutated")),
            _fmt_int(item.get("bits_flipped")),
            _fmt_int(item.get("nan_inf_induced")),
            _fmt_int(item.get("subnormals_induced")),
        ]
        for item in snap.fault_reports
    ]
    lines = render_data_table(
        headers,
        rows,
        max_width=width - 4,
        align_right=[False, False, True, True, True, True, True],
        ascii_only=ascii_only,
    )
    title = "FAULT INJECTION SUMMARY"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def render_ml_panel(snap: DashboardSnapshot, *, width: int, color: bool, ascii_only: bool) -> str:
    """Render layer-wise ML fault-sensitivity ranking panel."""
    headers = ["Target", "Sensitivity", "Rel L2", "Cosine", "NaN Rate", "Severity"]
    sorted_items = sorted(
        snap.ml_results,
        key=lambda row: float(row.get("sensitivity_score", 0.0)),
        reverse=True,
    )
    max_score = max(
        (float(item.get("sensitivity_score", 0.0)) for item in sorted_items),
        default=1.0,
    )
    scale = max(1e-9, max_score)
    rows: list[list[str]] = []
    for item in sorted_items:
        score = float(item.get("sensitivity_score", 0.0))
        bar = render_progress_bar(
            min(1.0, score / scale),
            width=12,
            ascii_only=ascii_only,
            color=color,
        )
        rows.append(
            [
                str(item.get("target_name", "layer")),
                _fmt_float(score, precision=4),
                _fmt_float(item.get("mean_relative_l2"), precision=4),
                _fmt_float(item.get("min_cosine_similarity"), precision=4),
                _fmt_float(item.get("non_finite_rate"), precision=4),
                bar,
            ]
        )
    lines = render_data_table(
        headers,
        rows,
        max_width=width - 4,
        align_right=[False, True, True, True, True, False],
        ascii_only=ascii_only,
    )
    title = "ML SENSITIVITY RANKING"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def render_report_dashboard(
    report: ReportInput,
    *,
    width: int = 96,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Render a multi-panel pure-Python TUI dashboard for any Kshar report."""
    snap = build_dashboard_snapshot(report)
    panels = [render_overview_panel(snap, width=width, color=color, ascii_only=ascii_only)]
    if snap.environment:
        panels.append(
            render_environment_panel(snap, width=width, color=color, ascii_only=ascii_only)
        )
    if snap.hdr_summary:
        panels.append(render_hdr_panel(snap, width=width, color=color, ascii_only=ascii_only))
    if snap.stress_results:
        panels.append(render_stress_panel(snap, width=width, color=color, ascii_only=ascii_only))
    if snap.fault_reports:
        panels.append(render_fault_panel(snap, width=width, color=color, ascii_only=ascii_only))
    if snap.ml_results:
        panels.append(render_ml_panel(snap, width=width, color=color, ascii_only=ascii_only))
    return "\n\n".join(panels)


def _resolve_event_items(
    events: Sequence[TelemetryEventPayload | Mapping[str, Any]] | None,
    event_hub: TelemetryEventHub | None,
    event_limit: int,
) -> Sequence[TelemetryEventPayload | Mapping[str, Any]]:
    if events is not None:
        return events
    if event_hub is not None:
        return event_hub.snapshot(limit=event_limit)
    return ()


def render_live_dashboard(
    client: KsharClient,
    *,
    event_hub: TelemetryEventHub | None = None,
    events: Sequence[TelemetryEventPayload | Mapping[str, Any]] | None = None,
    last_report: ReportInput | None = None,
    event_limit: int = 8,
    width: int = 96,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Poll a ``KsharClient`` endpoint and compose a live telemetry dashboard frame."""
    panels: list[str] = []
    try:
        health = client.health()
        info = client.system_info()
        status_tone = ANSI_GREEN if health.core_available else ANSI_YELLOW
        topo_summary = f"{info.physical_cores}C/{info.logical_cores}T (NUMA={info.numa_nodes})"
        sensor_summary = f"{info.cpu_freq_mhz:.0f} MHz / {info.cpu_temp_celsius:.1f} C"
        kv_rows = [
            ("Server Status", style_text(health.status.upper(), status_tone, color=color)),
            ("Kshar / Core", f"{health.kshar_version} / {info.core_build_version}"),
            ("ABI / Uptime", f"v{health.core_abi_version} / {health.uptime_sec:.1f}s"),
            ("Host / Arch", f"{info.os} ({info.arch})"),
            ("CPU Topology", topo_summary),
            ("Live Sensors", sensor_summary),
        ]
        live_title = style_text("KSHAR LIVE TELEMETRY MONITOR", ANSI_CYAN, color=color)
        live_lines = render_key_value_table(kv_rows, width=width - 4, key_width=18)
        live_box = render_box(
            live_title, live_lines, width=width, color=color, ascii_only=ascii_only
        )
        panels.append(live_box)
    except Exception as exc:
        err_line = style_text(f"Disconnected: {exc}", ANSI_RED, color=color)
        panels.append(
            render_box(
                "KSHAR LIVE TELEMETRY MONITOR",
                [err_line],
                width=width,
                color=color,
                ascii_only=ascii_only,
            )
        )
        if last_report is not None:
            report_txt = render_report_dashboard(
                last_report, width=width, color=color, ascii_only=ascii_only
            )
            panels.append(report_txt)
        return "\n\n".join(panels)

    event_items = _resolve_event_items(events, event_hub, event_limit)

    ev_rows: list[list[str]] = []
    for ev in list(event_items)[-max(1, event_limit) :]:
        if isinstance(ev, TelemetryEventPayload):
            ev_rows.append(
                [str(ev.sequence_id), ev.kind, ev.severity, f"{ev.value:.4g}", str(ev.payload)]
            )
        else:
            ev_rows.append(
                [
                    str(ev.get("sequence_id", "")),
                    str(ev.get("kind", "")),
                    str(ev.get("severity", "")),
                    str(ev.get("value", "")),
                    str(ev.get("payload", {})),
                ]
            )
    ev_lines = (
        render_data_table(
            ["Seq", "Kind", "Severity", "Value", "Payload"],
            ev_rows,
            max_width=width - 4,
            align_right=[True, False, False, True, False],
            ascii_only=ascii_only,
        )
        if ev_rows
        else ["(no telemetry events recorded yet)"]
    )
    ev_title = "RECENT TELEMETRY EVENTS"
    panels.append(render_box(ev_title, ev_lines, width=width, color=color, ascii_only=ascii_only))
    if last_report is not None:
        report_txt = render_report_dashboard(
            last_report, width=width, color=color, ascii_only=ascii_only
        )
        panels.append(report_txt)
    return "\n\n".join(panels)
