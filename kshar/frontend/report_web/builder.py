# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Static Zero-JS HTML5 and embedded SVG telemetry report generator."""

from __future__ import annotations

import base64
import html
import math
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from kshar import __version__
from kshar.analytics.diff import ReportDiffResult, ReportInput, diff_reports, normalize_report_input
from kshar.analytics.roofline import WorkloadRooflinePoint, evaluate_roofline_point
from kshar.exceptions import KsharValidationError
from kshar.frontend.report_web.svg_charts import (
    render_svg_drift_heatmap,
    render_svg_latency_histogram,
    render_svg_roofline_plot,
    render_svg_sensitivity_bars,
)
from kshar.frontend.tui.dashboard import DashboardSnapshot, build_dashboard_snapshot

_TEMPLATES_DIR = Path(__file__).resolve().parent / "templates"

_DEFAULT_CSS = """
:root {
  --bg: #131314;
  --surface: #1b1b1e;
  --surface-alt: #232327;
  --border: #2a2a2f;
  --ink: #e6e7ea;
  --ink-secondary: #b4b7c0;
  --muted: #8b8e98;
  --good-bg: rgba(74, 222, 128, 0.12);
  --good-fg: #4ade80;
  --good-border: rgba(74, 222, 128, 0.24);
  --bad-bg: rgba(248, 113, 113, 0.12);
  --bad-fg: #f87171;
  --bad-border: rgba(248, 113, 113, 0.24);
  --font-sans: "Inter", "Segoe UI", -apple-system, BlinkMacSystemFont, system-ui, sans-serif;
  --font-mono: "JetBrains Mono", "Cascadia Code", ui-monospace, SFMono-Regular, Menlo, Consolas,
    monospace;
}
* { box-sizing: border-box; }
body {
  margin: 0; padding: 28px 24px; background: var(--bg); color: var(--ink);
  font-family: var(--font-sans); font-size: 14px; line-height: 1.55;
  -webkit-font-smoothing: antialiased;
}
.container { max-width: 1080px; margin: 0 auto; }
.header-card, .section-card {
  background: var(--surface); border: 1px solid var(--border);
  border-radius: 8px; padding: 18px 20px; margin-bottom: 16px;
}
.header-title-row { display: flex; align-items: center; gap: 12px; margin-bottom: 8px; }
.brand-logo {
  width: 32px; height: 32px; border-radius: 6px; border: 1px solid var(--border);
  object-fit: cover; flex-shrink: 0; display: block;
}
.header-card h1 { margin: 0; font-size: 19px; font-weight: 600; letter-spacing: -0.015em; }
.section-card h2 { margin: 0 0 12px 0; font-size: 15px; font-weight: 600; letter-spacing: -0.01em; }
.kpi-grid {
  display: grid; grid-template-columns: repeat(auto-fit, minmax(180px, 1fr));
  gap: 12px; margin-bottom: 16px;
}
.kpi-card {
  background: var(--surface); border: 1px solid var(--border);
  border-radius: 8px; padding: 14px 16px;
}
.kpi-label { font-size: 11px; font-weight: 500; color: var(--muted); text-transform: uppercase; }
.kpi-value { font-family: var(--font-mono); font-size: 19px; font-weight: 600; margin-top: 4px; }
table { width: 100%; border-collapse: collapse; margin-top: 12px; font-size: 13px; }
th, td { padding: 8px 10px; border-bottom: 1px solid var(--border); text-align: left; }
th {
  background: var(--surface-alt); font-weight: 500; font-size: 12px; color: var(--ink-secondary);
}
.num { text-align: right; font-family: var(--font-mono); font-variant-numeric: tabular-nums; }
.badge {
  display: inline-block; padding: 2px 9px; border-radius: 999px;
  font-family: var(--font-mono); font-size: 11px; font-weight: 600;
}
.badge-ok {
  background: var(--good-bg); color: var(--good-fg); border: 1px solid var(--good-border);
}
.badge-fail {
  background: var(--bad-bg); color: var(--bad-fg); border: 1px solid var(--bad-border);
}
.chart-wrap { margin-top: 12px; overflow-x: auto; }
.kshar-svg { width: 100%; max-width: 820px; height: auto; display: block; }
.meta-row { color: var(--muted); font-size: 13px; margin: 0; }
code {
  background: var(--surface-alt); color: #93c5fd; border: 1px solid var(--border);
  padding: 1px 6px; border-radius: 5px; font-family: var(--font-mono); font-size: 12px;
}
""".strip()

_DEFAULT_BASE_HTML = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{{TITLE}}</title>
{{FAVICON_TAG}}
<style>{{STYLES}}</style>
</head>
<body>
<div class="container">
{{BODY}}
</div>
</body>
</html>
"""


@dataclass(frozen=True, slots=True)
class StaticReportConfig:
    """Presentation options for static Zero-JS HTML/SVG report assembly."""

    title: str = "Kshar Telemetry Report"
    max_layers: int = 12
    max_diff_rows: int = 24
    include_heatmap: bool = True


def _esc(text: Any) -> str:
    return html.escape(str(text), quote=True)


def _read_optional_asset(name: str) -> str:
    path = _TEMPLATES_DIR / name
    if path.is_file() and path.stat().st_size > 0:
        return path.read_text(encoding="utf-8")
    return ""


def _read_logo_data_uri() -> str:
    logo_path = _TEMPLATES_DIR / "kshar_logo.jpg"
    if logo_path.is_file() and logo_path.stat().st_size > 0:
        encoded = base64.b64encode(logo_path.read_bytes()).decode("ascii")
        return f"data:image/jpeg;base64,{encoded}"
    return ""


def _fmt_num(val: Any, *, precision: int = 2) -> str:
    if val is None:
        return "n/a"
    try:
        num = float(val)
    except (TypeError, ValueError):
        return "n/a"
    if not math.isfinite(num):
        return "n/a"
    return f"{num:,.{precision}f}"


def _render_html_table(
    headers: Sequence[str],
    rows: Sequence[Sequence[str]],
    *,
    numeric_cols: set[int],
) -> str:
    if not rows:
        return '<p class="meta-row">(no records)</p>'
    th_cells = "".join(
        f'<th class="num">{_esc(h)}</th>' if idx in numeric_cols else f"<th>{_esc(h)}</th>"
        for idx, h in enumerate(headers)
    )
    body_rows: list[str] = []
    for row in rows:
        tds = "".join(
            f'<td class="num">{_esc(c)}</td>' if idx in numeric_cols else f"<td>{_esc(c)}</td>"
            for idx, c in enumerate(row)
        )
        body_rows.append(f"<tr>{tds}</tr>")
    return f"<table><thead><tr>{th_cells}</tr></thead><tbody>{''.join(body_rows)}</tbody></table>"


def _roofline_points_from_snap(snap: DashboardSnapshot) -> list[WorkloadRooflinePoint]:
    if snap.roofline is None:
        return []
    points: list[WorkloadRooflinePoint] = []
    for item in snap.stress_results:
        ops = float(item.get("total_ops", 0.0) or 0.0)
        elapsed_ns = float(item.get("elapsed_ns", 0.0) or 0.0)
        gib_s = float(item.get("gib_per_sec", 0.0) or 0.0)
        if ops <= 0.0 or elapsed_ns <= 0.0:
            continue
        elapsed_sec = elapsed_ns / 1_000_000_000.0
        bytes_moved = max(1.0, gib_s * (1024.0**3) * elapsed_sec)
        points.append(
            evaluate_roofline_point(
                name=str(item.get("kind", "stress")),
                flops=ops,
                bytes_moved=bytes_moved,
                elapsed_sec=elapsed_sec,
                ceiling=snap.roofline,
            )
        )
    return points


def _render_kpi_cards(snap: DashboardSnapshot) -> str:
    hdr = snap.hdr_summary
    p99_txt = _fmt_num(hdr.get("p99"), precision=2) + " ns" if hdr.get("p99") is not None else "n/a"
    peak_bw = max(
        (float(r.get("gib_per_sec", 0.0) or 0.0) for r in snap.stress_results),
        default=0.0,
    )
    bw_txt = f"{peak_bw:.2f} GiB/s" if snap.stress_results else "n/a"
    top_ml = max(
        (float(m.get("sensitivity_score", 0.0) or 0.0) for m in snap.ml_results),
        default=0.0,
    )
    ml_txt = f"{top_ml:.4f}" if snap.ml_results else "n/a"
    total_mut = sum(int(f.get("elements_mutated", 0) or 0) for f in snap.fault_reports)
    cards = [
        ("p99 Latency", p99_txt),
        ("Peak Bandwidth", bw_txt),
        ("Faults Mutated", f"{total_mut:,}"),
        ("Peak Sensitivity", ml_txt),
    ]
    blocks = [
        '<div class="kpi-card">'
        f'<div class="kpi-label">{_esc(lbl)}</div>'
        f'<div class="kpi-value">{_esc(val)}</div>'
        "</div>"
        for lbl, val in cards
    ]
    return f'<div class="kpi-grid">{"".join(blocks)}</div>'


def _render_diff_section(diff_res: ReportDiffResult, max_rows: int) -> str:
    badge_cls = "badge-ok" if diff_res.passed else "badge-fail"
    verdict = "PASS" if diff_res.passed else "FAIL"
    ordered = sorted(diff_res.deltas, key=lambda d: (not d.regressed, -abs(d.rel_delta)))
    rows = [
        [
            "REGR" if d.regressed else ("IMPR" if d.improved else "OK"),
            d.category,
            d.target,
            d.metric,
            f"{d.baseline_value:.4g}",
            f"{d.candidate_value:.4g}",
            f"{d.rel_delta * 100.0:+.1f}%",
        ]
        for d in ordered[: max(1, max_rows)]
    ]
    table_html = _render_html_table(
        ["Flag", "Category", "Target", "Metric", "Baseline", "Candidate", "Rel Delta"],
        rows,
        numeric_cols={4, 5, 6},
    )
    return (
        '<section class="section-card">'
        f'<h2>Regression Diff <span class="badge {badge_cls}">{_esc(verdict)}</span></h2>'
        f'<p class="meta-row">Baseline: {_esc(diff_res.baseline_run_id)} '
        f"&rarr; Candidate: {_esc(diff_res.candidate_run_id)} "
        f"(regressed={len(diff_res.regressions)}, improved={len(diff_res.improvements)})</p>"
        f"{table_html}</section>"
    )


def _render_sections(
    snap: DashboardSnapshot,
    cfg: StaticReportConfig,
    diff_res: ReportDiffResult | None,
) -> dict[str, str]:
    status_upper = snap.status.upper()
    badge_cls = "badge-fail" if "FAIL" in status_upper or "ERR" in status_upper else "badge-ok"

    env_html = ""
    if snap.environment:
        env = snap.environment
        env_rows = [[str(k), str(v)] for k, v in sorted(env.items())]
        env_html = (
            '<section class="section-card"><h2>Environment &amp; Topology</h2>'
            + _render_html_table(["Property", "Value"], env_rows, numeric_cols=set())
            + "</section>"
        )

    lat_html = ""
    if snap.hdr_summary:
        svg_lat = render_svg_latency_histogram(snap.hdr_summary)
        lat_rows = [
            [
                _fmt_num(snap.hdr_summary.get("min_value")),
                _fmt_num(snap.hdr_summary.get("p50")),
                _fmt_num(snap.hdr_summary.get("p95")),
                _fmt_num(snap.hdr_summary.get("p99")),
                _fmt_num(snap.hdr_summary.get("p99_9")),
                _fmt_num(snap.hdr_summary.get("max_value")),
            ]
        ]
        lat_html = (
            '<section class="section-card"><h2>Latency &amp; Jitter Telemetry</h2>'
            f'<div class="chart-wrap">{svg_lat}</div>'
            + _render_html_table(
                ["Min (ns)", "p50 (ns)", "p95 (ns)", "p99 (ns)", "p99.9 (ns)", "Max (ns)"],
                lat_rows,
                numeric_cols={0, 1, 2, 3, 4, 5},
            )
            + "</section>"
        )

    stress_html = ""
    if snap.stress_results:
        pts = _roofline_points_from_snap(snap)
        svg_roof = render_svg_roofline_plot(snap.roofline, pts)
        s_rows = [
            [
                str(r.get("kind", "stress")),
                str(r.get("threads", r.get("threads_used", 1))),
                _fmt_num(r.get("ops_per_sec"), precision=0),
                _fmt_num(r.get("gib_per_sec"), precision=2),
                _fmt_num(float(r.get("elapsed_ns", 0.0) or 0.0) / 1_000_000.0, precision=2),
            ]
            for r in snap.stress_results
        ]
        stress_html = (
            '<section class="section-card"><h2>Stress &amp; Roofline Throughput</h2>'
            f'<div class="chart-wrap">{svg_roof}</div>'
            + _render_html_table(
                ["Kernel", "Threads", "Ops/s", "Bandwidth (GiB/s)", "Elapsed (ms)"],
                s_rows,
                numeric_cols={1, 2, 3, 4},
            )
            + "</section>"
        )

    fault_html = ""
    if snap.fault_reports:
        f_rows = [
            [
                str(f.get("target_name", "tensor")),
                str(f.get("dtype", "float32")),
                str(int(f.get("total_elements", 0) or 0)),
                str(int(f.get("elements_mutated", 0) or 0)),
                str(int(f.get("bits_flipped", 0) or 0)),
                str(int(f.get("nan_inf_induced", 0) or 0)),
            ]
            for f in snap.fault_reports
        ]
        fault_html = (
            '<section class="section-card"><h2>Fault Injection Summary</h2>'
            + _render_html_table(
                ["Target", "DType", "Elements", "Mutated", "Bits", "NaN/Inf"],
                f_rows,
                numeric_cols={2, 3, 4, 5},
            )
            + "</section>"
        )

    ml_html = ""
    if snap.ml_results:
        svg_bars = render_svg_sensitivity_bars(snap.ml_results, max_bars=cfg.max_layers)
        heatmap_block = ""
        if cfg.include_heatmap:
            svg_heat = render_svg_drift_heatmap(snap.ml_results, max_rows=cfg.max_layers)
            heatmap_block = f'<div class="chart-wrap">{svg_heat}</div>'
        m_rows = [
            [
                str(m.get("target_name", "layer")),
                _fmt_num(m.get("sensitivity_score"), precision=4),
                _fmt_num(m.get("mean_relative_l2"), precision=4),
                _fmt_num(m.get("min_cosine_similarity"), precision=4),
                _fmt_num(m.get("non_finite_rate"), precision=4),
            ]
            for m in sorted(
                snap.ml_results,
                key=lambda x: float(x.get("sensitivity_score", 0.0) or 0.0),
                reverse=True,
            )[: cfg.max_layers]
        ]
        ml_html = (
            '<section class="section-card"><h2>ML Fault-Sensitivity Analysis</h2>'
            f'<div class="chart-wrap">{svg_bars}</div>{heatmap_block}'
            + _render_html_table(
                ["Layer", "Sensitivity", "Rel L2", "Cosine", "NaN Rate"],
                m_rows,
                numeric_cols={1, 2, 3, 4},
            )
            + "</section>"
        )

    logo_uri = _read_logo_data_uri()
    logo_html = (
        f'<img class="brand-logo" src="{logo_uri}" alt="Kshar" width="32" height="32">'
        if logo_uri
        else ""
    )
    diff_html = _render_diff_section(diff_res, cfg.max_diff_rows) if diff_res is not None else ""
    header_card = (
        '<header class="header-card">'
        f'<div class="header-title-row">{logo_html}'
        f'<h1>{_esc(cfg.title)} <span class="badge {badge_cls}">{_esc(status_upper)}</span></h1>'
        "</div>"
        f'<p class="meta-row">Campaign: <strong>{_esc(snap.campaign_id)}</strong> | '
        f"Run ID: <strong>{_esc(snap.run_id)}</strong> | Seed: {_esc(snap.seed)} | "
        f"Timestamp: {_esc(snap.started_at_utc)} | Kshar v{_esc(__version__)}</p>"
        "</header>"
    )
    kpis = _render_kpi_cards(snap)
    body_default = "\n".join(
        [
            header_card,
            kpis,
            env_html,
            lat_html,
            stress_html,
            fault_html,
            ml_html,
            diff_html,
        ]
    )
    return {
        "REPORT_TITLE": _esc(cfg.title),
        "LOGO_HTML": logo_html,
        "STATUS_BADGE_CLASS": badge_cls,
        "CAMPAIGN_ID": _esc(snap.campaign_id),
        "RUN_ID": _esc(snap.run_id),
        "STATUS": _esc(status_upper),
        "SEED": _esc(snap.seed),
        "GENERATED_AT_UTC": _esc(snap.started_at_utc),
        "CONFIG_DIGEST": _esc(snap.config_digest_sha256[:16] or "n/a"),
        "KSHAR_VERSION": _esc(__version__),
        "KPI_CARDS_HTML": kpis,
        "ENV_SECTION_HTML": env_html,
        "LATENCY_SECTION_HTML": lat_html,
        "STRESS_SECTION_HTML": stress_html,
        "FAULT_SECTION_HTML": fault_html,
        "ML_SECTION_HTML": ml_html,
        "DIFF_SECTION_HTML": diff_html,
        "DEFAULT_BODY": body_default,
    }


def _apply_placeholders(template: str, mapping: Mapping[str, str]) -> str:
    rendered = template
    for key, value in mapping.items():
        rendered = rendered.replace("{{" + key + "}}", value)
    return rendered


def build_static_report_html(
    report: ReportInput,
    *,
    diff_against: ReportInput | None = None,
    config: StaticReportConfig | None = None,
) -> str:
    """Compile a self-contained Zero-JS HTML5 report with inline SVG telemetry charts."""
    cfg = config if config is not None else StaticReportConfig()
    doc = normalize_report_input(report)
    snap = build_dashboard_snapshot(doc)
    diff_res = diff_reports(diff_against, doc) if diff_against is not None else None
    tokens = _render_sections(snap, cfg, diff_res)

    styles = _read_optional_asset("styles.css") or _DEFAULT_CSS
    report_tpl = _read_optional_asset("report.html")
    body_html = _apply_placeholders(report_tpl, tokens) if report_tpl else tokens["DEFAULT_BODY"]

    logo_uri = _read_logo_data_uri()
    favicon_tag = f'  <link rel="icon" type="image/jpeg" href="{logo_uri}">' if logo_uri else ""
    base_tpl = _read_optional_asset("base.html") or _DEFAULT_BASE_HTML
    page_tokens = {
        "TITLE": _esc(f"{cfg.title} - {snap.campaign_id}"),
        "FAVICON_TAG": favicon_tag,
        "STYLES": styles,
        "BODY": body_html,
    }
    html_out = _apply_placeholders(base_tpl, page_tokens)
    if "<script" in html_out.lower():
        raise KsharValidationError("Zero-JS policy violation: <script> detected in HTML output")
    return html_out


def write_static_report(
    report: ReportInput,
    out_path: str | Path,
    *,
    diff_against: ReportInput | None = None,
    config: StaticReportConfig | None = None,
) -> Path:
    """Render and write a self-contained static HTML/SVG report to ``out_path``."""
    html_text = build_static_report_html(report, diff_against=diff_against, config=config)
    dest = Path(out_path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(html_text, encoding="utf-8")
    return dest
