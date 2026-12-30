# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Interactive and snapshot-capable TUI inspectors for jitter, diffs, events, and traces."""

from __future__ import annotations

import math
import sys
import time
from collections.abc import Mapping, Sequence
from typing import Any, Protocol

from numpy.typing import ArrayLike

from kshar.analytics.diff import RegressionThresholds, ReportDiffResult, ReportInput, diff_reports
from kshar.analytics.jitter import (
    analyze_jitter,
    compute_tail_amplification,
    histogram_from_hdr_summary,
)
from kshar.api.schemas import TelemetryEventPayload
from kshar.api.sdk import KsharClient
from kshar.api.server import TelemetryEventHub
from kshar.exceptions import KsharValidationError
from kshar.frontend.tui.dashboard import (
    build_dashboard_snapshot,
    render_environment_panel,
    render_fault_panel,
    render_hdr_panel,
    render_live_dashboard,
    render_ml_panel,
    render_overview_panel,
    render_report_dashboard,
    render_stress_panel,
)
from kshar.frontend.tui.widgets import (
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

VALID_INSPECTOR_SECTIONS = frozenset(
    {"all", "overview", "environment", "hdr", "stress", "faults", "ml"}
)


class _TextStream(Protocol):
    def write(self, s: str, /) -> int: ...
    def flush(self) -> object: ...


def _coerce_hdr_numeric_map(raw: Mapping[str, Any]) -> dict[str, int | float]:
    out: dict[str, int | float] = {}
    for key, val in raw.items():
        if isinstance(val, int) and not isinstance(val, bool):
            out[str(key)] = val
        elif isinstance(val, float) and math.isfinite(val):
            out[str(key)] = val
    return out


def _coerce_float_samples(samples: ArrayLike) -> list[float]:
    report = analyze_jitter(samples)
    q = report.quantiles
    return [q.min_ns, q.p50_ns, q.p90_ns, q.p95_ns, q.p99_ns, q.p99_9_ns, q.max_ns]


def _bucket_counts(values: Sequence[float], bins: int) -> list[tuple[float, float, int]]:
    if not values:
        return []
    n_bins = max(2, bins)
    lo = min(values)
    hi = max(values)
    span = hi - lo
    if span <= 0.0:
        return [(lo, hi, len(values))]
    width = span / float(n_bins)
    counts = [0] * n_bins
    for val in values:
        idx = min(n_bins - 1, max(0, int((val - lo) / width)))
        counts[idx] += 1
    return [(lo + i * width, lo + (i + 1) * width, counts[i]) for i in range(n_bins)]


def inspect_jitter_panel(
    samples_or_hdr: ArrayLike | Mapping[str, Any],
    *,
    title: str = "JITTER & HISTOGRAM INSPECTOR",
    width: int = 96,
    bins: int = 12,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Render jitter summary stats, sparkline, and bucket histogram bar chart."""
    if isinstance(samples_or_hdr, Mapping):
        hdr_map = _coerce_hdr_numeric_map(samples_or_hdr)
        q = histogram_from_hdr_summary(hdr_map)
        amp_99 = compute_tail_amplification(q.p50_ns, q.p99_ns)
        amp_999 = compute_tail_amplification(q.p50_ns, q.p99_9_ns)
        series = [q.min_ns, q.p50_ns, q.p90_ns, q.p95_ns, q.p99_ns, q.p99_9_ns, q.max_ns]
        kv_rows = [
            ("Source", f"HDR summary ({q.count:,} samples)"),
            ("Min / p50 (ns)", f"{q.min_ns:.2f} / {q.p50_ns:.2f}"),
            ("p90 / p95 (ns)", f"{q.p90_ns:.2f} / {q.p95_ns:.2f}"),
            ("p99 / p99.9 (ns)", f"{q.p99_ns:.2f} / {q.p99_9_ns:.2f}"),
            ("Max / IQR (ns)", f"{q.max_ns:.2f} / {q.iqr_ns:.2f}"),
            ("Tail Amp (99/99.9)", f"{amp_99:.2f}x / {amp_999:.2f}x"),
            ("Quantile Sparkline", render_sparkline(series, width=28, ascii_only=ascii_only)),
        ]
        lines = render_key_value_table(kv_rows, width=width - 4, key_width=20)
        lines.append("")
        q_denom = max(1e-9, q.max_ns)
        markers = [
            ("p50  ", q.p50_ns),
            ("p90  ", q.p90_ns),
            ("p95  ", q.p95_ns),
            ("p99  ", q.p99_ns),
            ("p99.9", q.p99_9_ns),
            ("max  ", q.max_ns),
        ]
        for label, val in markers:
            bar = render_progress_bar(val / q_denom, width=20, ascii_only=ascii_only, color=color)
            lines.append(f"{label}  {bar}  {val:9.2f} ns")
        return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)

    report = analyze_jitter(samples_or_hdr)
    q = report.quantiles
    tail_txt = (
        f"{report.tail_amplification_p99_p50:.2f}x / "
        f"{report.tail_amplification_p999_p50:.2f}x"
    )
    spike_txt = (
        f"{report.spike_count} ({report.spike_ratio * 100.0:.2f}%), "
        f"first={report.spike_indices[:5]}"
    )
    series_q = _coerce_float_samples(samples_or_hdr)
    spark = render_sparkline(series_q, width=28, ascii_only=ascii_only)
    kv_rows = [
        ("Count / Mean", f"{q.count:,} / {report.mean_ns:.2f} ns (sd={report.stddev_ns:.2f})"),
        ("p50 / p95 / p99", f"{q.p50_ns:.2f} / {q.p95_ns:.2f} / {q.p99_ns:.2f} ns"),
        ("p99.9 / Max", f"{q.p99_9_ns:.2f} / {q.max_ns:.2f} ns"),
        ("Tail Amp (99/99.9)", tail_txt),
        (
            "RFC3550 / Lag1 AC",
            f"{report.smoothed_rfc3550_jitter_ns:.2f} ns / {report.lag1_autocorrelation:.3f}",
        ),
        ("Outlier Spikes", spike_txt),
        ("Quantile Sparkline", spark),
    ]
    lines = render_key_value_table(kv_rows, width=width - 4, key_width=20)
    buckets = _bucket_counts(series_q, bins)
    peak = max((cnt for _, _, cnt in buckets), default=1)
    hist_denom = max(1, peak)
    lines.append("")
    for lo, hi, cnt in buckets:
        bar = render_progress_bar(
            float(cnt) / float(hist_denom), width=20, ascii_only=ascii_only, color=color
        )
        lines.append(f"[{lo:8.1f}, {hi:8.1f}] ns  {bar} ({cnt})")
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def inspect_diff_panel(
    diff_result: ReportDiffResult,
    *,
    width: int = 96,
    max_rows: int = 20,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Render a TUI regression comparison table from a ``ReportDiffResult``."""
    verdict = "PASS" if diff_result.passed else "FAIL"
    tone = ANSI_GREEN if diff_result.passed else ANSI_RED
    run_pair = f"{diff_result.baseline_run_id} -> {diff_result.candidate_run_id}"
    counts_txt = (
        f"total={len(diff_result.deltas)}  regressed={len(diff_result.regressions)}  "
        f"improved={len(diff_result.improvements)}"
    )
    summary_rows = [
        ("Verdict", style_text(verdict, tone, color=color)),
        ("Baseline -> Candidate", run_pair),
        ("Delta Counts", counts_txt),
    ]
    lines = render_key_value_table(summary_rows, width=width - 4, key_width=22)
    lines.append("")

    ordered = sorted(diff_result.deltas, key=lambda d: (not d.regressed, -abs(d.rel_delta)))
    table_rows: list[list[str]] = []
    for delta in ordered[: max(1, max_rows)]:
        status = "REGR" if delta.regressed else ("IMPR" if delta.improved else "OK")
        if delta.regressed:
            status = style_text(status, ANSI_RED, color=color)
        elif delta.improved:
            status = style_text(status, ANSI_GREEN, color=color)
        table_rows.append(
            [
                status,
                delta.category,
                delta.target,
                delta.metric,
                f"{delta.baseline_value:.4g}",
                f"{delta.candidate_value:.4g}",
                f"{delta.rel_delta * 100.0:+.1f}%",
            ]
        )
    if table_rows:
        lines.extend(
            render_data_table(
                ["Flag", "Category", "Target", "Metric", "Base", "Cand", "Rel"],
                table_rows,
                max_width=width - 4,
                align_right=[False, False, False, False, True, True, True],
                ascii_only=ascii_only,
            )
        )
    else:
        lines.append("(no overlapping metrics found between baseline and candidate)")
    title = "REGRESSION DIFF INSPECTOR"
    return render_box(title, lines, width=width, color=color, ascii_only=ascii_only)


def inspect_report_diff(
    baseline: ReportInput,
    candidate: ReportInput,
    *,
    thresholds: RegressionThresholds | None = None,
    width: int = 96,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Compute and render regression diff TUI panel between two reports."""
    result = diff_reports(baseline, candidate, thresholds=thresholds)
    return inspect_diff_panel(result, width=width, color=color, ascii_only=ascii_only)


def inspect_events_panel(
    events: Sequence[TelemetryEventPayload | Mapping[str, Any]],
    *,
    width: int = 96,
    limit: int = 16,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Render structured event stream rows inside an inspector frame."""
    rows: list[list[str]] = []
    for item in list(events)[-max(1, limit) :]:
        if isinstance(item, TelemetryEventPayload):
            rows.append(
                [
                    str(item.sequence_id),
                    item.kind,
                    item.severity,
                    f"{item.value:.4g}",
                    str(item.payload),
                ]
            )
        else:
            rows.append(
                [
                    str(item.get("sequence_id", "")),
                    str(item.get("kind", "")),
                    str(item.get("severity", "")),
                    str(item.get("value", "")),
                    str(item.get("payload", {})),
                ]
            )
    body = (
        render_data_table(
            ["Seq", "Kind", "Severity", "Value", "Payload"],
            rows,
            max_width=width - 4,
            align_right=[True, False, False, True, False],
            ascii_only=ascii_only,
        )
        if rows
        else [style_text("(no telemetry events)", ANSI_YELLOW, color=color)]
    )
    title = "TELEMETRY EVENT STREAM"
    return render_box(title, body, width=width, color=color, ascii_only=ascii_only)


def inspect_report_detail(
    report: ReportInput,
    *,
    section: str = "all",
    width: int = 96,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Render a full report or a single focused section panel."""
    key = section.strip().lower()
    if key not in VALID_INSPECTOR_SECTIONS:
        valid = ", ".join(sorted(VALID_INSPECTOR_SECTIONS))
        raise KsharValidationError(f"Unknown inspector section '{section}'; valid: {valid}")
    if key == "all":
        return render_report_dashboard(report, width=width, color=color, ascii_only=ascii_only)
    snap = build_dashboard_snapshot(report)
    if key == "overview":
        return render_overview_panel(snap, width=width, color=color, ascii_only=ascii_only)
    if key == "environment":
        return render_environment_panel(snap, width=width, color=color, ascii_only=ascii_only)
    if key == "hdr":
        return render_hdr_panel(snap, width=width, color=color, ascii_only=ascii_only)
    if key == "stress":
        return render_stress_panel(snap, width=width, color=color, ascii_only=ascii_only)
    if key == "faults":
        return render_fault_panel(snap, width=width, color=color, ascii_only=ascii_only)
    return render_ml_panel(snap, width=width, color=color, ascii_only=ascii_only)


class TuiMonitorApp:
    """Stateful pure-Python terminal monitor controller for live or report telemetry."""

    def __init__(
        self,
        *,
        client: KsharClient | None = None,
        event_hub: TelemetryEventHub | None = None,
        report: ReportInput | None = None,
        width: int = 96,
        color: bool = False,
        ascii_only: bool = False,
    ) -> None:
        """Initialize monitor controller targeting a live server and/or static report."""
        if client is None and report is None:
            raise KsharValidationError("TuiMonitorApp requires either 'client' or 'report'")
        self.client = client
        self.event_hub = event_hub
        self.report = report
        self.width = max(40, int(width))
        self.color = bool(color)
        self.ascii_only = bool(ascii_only)
        self.frames_rendered = 0

    def render_frame(self, section: str = "all") -> str:
        """Render a single terminal dashboard or section inspector frame."""
        if self.client is not None:
            return render_live_dashboard(
                self.client,
                event_hub=self.event_hub,
                last_report=self.report,
                width=self.width,
                color=self.color,
                ascii_only=self.ascii_only,
            )
        if self.report is None:
            raise KsharValidationError("TuiMonitorApp report source is missing")
        return inspect_report_detail(
            self.report,
            section=section,
            width=self.width,
            color=self.color,
            ascii_only=self.ascii_only,
        )

    def run_once(self, *, section: str = "all", stream: _TextStream | None = None) -> str:
        """Render one frame, optionally write it to ``stream``, and return its text."""
        frame = self.render_frame(section=section)
        self.frames_rendered += 1
        if stream is not None:
            stream.write(frame + "\n")
            stream.flush()
        return frame

    def run_loop(
        self,
        *,
        section: str = "all",
        interval_sec: float = 0.5,
        max_frames: int = 10,
        clear_screen: bool = False,
        stream: _TextStream | None = None,
    ) -> int:
        """Poll and render bounded frames until ``max_frames`` is reached or interrupted."""
        if max_frames <= 0:
            raise KsharValidationError("max_frames must be >= 1")
        if interval_sec < 0.0:
            raise KsharValidationError("interval_sec must be >= 0.0")
        target: _TextStream = stream if stream is not None else sys.stdout
        rendered = 0
        try:
            for idx in range(max_frames):
                frame = self.render_frame(section=section)
                if clear_screen:
                    target.write("\x1b[2J\x1b[H")
                elif idx > 0:
                    target.write("\n")
                target.write(frame + "\n")
                target.flush()
                rendered += 1
                self.frames_rendered += 1
                if idx + 1 < max_frames and interval_sec > 0.0:
                    time.sleep(interval_sec)
        except KeyboardInterrupt:
            pass
        return rendered
