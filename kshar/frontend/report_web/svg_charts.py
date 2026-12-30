# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Pure-Python SVG chart primitives for static Zero-JS telemetry reports."""

from __future__ import annotations

import html
import math
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from typing import Any

from kshar.analytics.jitter import analyze_jitter, histogram_from_hdr_summary
from kshar.analytics.roofline import RooflineCeiling, WorkloadRooflinePoint, sample_roofline_curve
from kshar.frontend.tui.dashboard import coerce_hdr_numeric_map

_SVG_BG = "#161619"
_SVG_BORDER = "#2a2a2f"
_SVG_GRID = "#232327"
_SVG_TITLE = "#e6e7ea"
_SVG_SUB = "#8b8e98"
_SVG_LABEL = "#b4b7c0"
_SVG_TRACK = "#232327"


@dataclass(frozen=True, slots=True)
class SvgBarDatum:
    """One labeled horizontal or vertical SVG bar entry."""

    label: str
    value: float
    subtitle: str = ""
    color: str | None = None


def _esc(text: str) -> str:
    return html.escape(str(text), quote=True)


def _finite(value: Any, default: float = 0.0) -> float:
    if value is None:
        return default
    try:
        num = float(value)
    except (TypeError, ValueError):
        return default
    return num if math.isfinite(num) else default


def _truncate(text: str, max_len: int) -> str:
    clean = str(text).strip()
    if len(clean) <= max_len:
        return clean
    return clean[: max(1, max_len - 3)] + "..."


def _severity_color(ratio: float) -> str:
    clamped = max(0.0, min(1.0, ratio))
    if clamped >= 0.70:
        return "#f87171"
    if clamped >= 0.35:
        return "#fbbf24"
    return "#60a5fa"


def render_svg_empty_state(
    message: str,
    *,
    title: str = "Kshar Chart",
    width: int = 720,
    height: int = 160,
) -> str:
    """Render a bordered SVG placeholder panel when no numeric series is available."""
    w = max(240, int(width))
    h = max(100, int(height))
    cy = h // 2 + 4
    return "\n".join(
        [
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" '
            f'role="img" aria-label="{_esc(title)}" class="kshar-svg">',
            f'  <rect x="0" y="0" width="{w}" height="{h}" rx="8" '
            f'fill="{_SVG_BG}" stroke="{_SVG_BORDER}" stroke-width="1"/>',
            f'  <text x="16" y="26" font-size="13" font-weight="600" '
            f'fill="{_SVG_TITLE}">{_esc(title)}</text>',
            f'  <text x="{w // 2}" y="{cy}" text-anchor="middle" font-size="13" '
            f'fill="{_SVG_SUB}">{_esc(message)}</text>',
            "</svg>",
        ]
    )


def render_svg_latency_histogram(
    quantiles_or_samples: Mapping[str, Any] | Sequence[float],
    *,
    title: str = "Latency Quantile Profile (ns)",
    width: int = 720,
    height: int = 260,
) -> str:
    """Render an SVG bar chart over HDR quantile milestones or raw nanosecond latencies."""
    if isinstance(quantiles_or_samples, Mapping):
        numeric_map = coerce_hdr_numeric_map(quantiles_or_samples)
        if int(numeric_map.get("total_count", 0)) <= 0:
            return render_svg_empty_state("No HDR latency samples recorded", title=title)
        q = histogram_from_hdr_summary(numeric_map)
        subtitle_txt = f"n={q.count:,}  p50={q.p50_ns:.1f}ns  p99={q.p99_ns:.1f}ns"
    else:
        if not quantiles_or_samples:
            return render_svg_empty_state("No latency samples recorded", title=title)
        report = analyze_jitter(quantiles_or_samples)
        q = report.quantiles
        subtitle_txt = (
            f"n={q.count:,}  mean={report.mean_ns:.1f}ns  "
            f"tail99={report.tail_amplification_p99_p50:.2f}x"
        )

    bars = [
        ("min", q.min_ns, "#38bdf8"),
        ("p50", q.p50_ns, "#60a5fa"),
        ("p90", q.p90_ns, "#818cf8"),
        ("p95", q.p95_ns, "#fbbf24"),
        ("p99", q.p99_ns, "#fb923c"),
        ("p99.9", q.p99_9_ns, "#f87171"),
        ("max", q.max_ns, "#ef4444"),
    ]
    w = max(360, int(width))
    h = max(180, int(height))
    pad_l, pad_r, pad_t, pad_b = 64, 24, 52, 42
    plot_w = w - pad_l - pad_r
    plot_h = h - pad_t - pad_b
    peak = max((val for _, val, _ in bars), default=1.0)
    max_val = max(1e-9, peak * 1.1)

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" '
        f'role="img" aria-label="{_esc(title)}" class="kshar-svg">',
        f'  <rect x="0" y="0" width="{w}" height="{h}" rx="8" '
        f'fill="{_SVG_BG}" stroke="{_SVG_BORDER}" stroke-width="1"/>',
        f'  <text x="18" y="26" font-size="13" font-weight="600" '
        f'fill="{_SVG_TITLE}">{_esc(title)}</text>',
        f'  <text x="{w - 18}" y="26" text-anchor="end" font-size="11" '
        f'fill="{_SVG_SUB}">{_esc(subtitle_txt)}</text>',
    ]
    for frac in (0.0, 0.25, 0.5, 0.75, 1.0):
        y = pad_t + plot_h * (1.0 - frac)
        tick_val = max_val * frac
        parts.append(
            f'  <line x1="{pad_l}" y1="{y:.1f}" x2="{w - pad_r}" y2="{y:.1f}" '
            f'stroke="{_SVG_GRID}" stroke-dasharray="3 3"/>'
        )
        parts.append(
            f'  <text x="{pad_l - 8}" y="{y + 4:.1f}" text-anchor="end" '
            f'font-size="10" fill="{_SVG_SUB}">{tick_val:.1f}</text>'
        )

    slot_w = float(plot_w) / float(len(bars))
    bar_w = max(14.0, slot_w * 0.58)
    for idx, (label, val, fill_hex) in enumerate(bars):
        bar_h = max(2.0, (val / max_val) * plot_h) if val > 0.0 else 0.0
        cx = pad_l + (idx + 0.5) * slot_w
        bx = cx - bar_w * 0.5
        by = pad_t + plot_h - bar_h
        parts.append(
            f'  <rect x="{bx:.1f}" y="{by:.1f}" width="{bar_w:.1f}" height="{bar_h:.1f}" '
            f'rx="3" fill="{fill_hex}"><title>{_esc(label)}: {val:.2f} ns</title></rect>'
        )
        parts.append(
            f'  <text x="{cx:.1f}" y="{max(pad_t + 10, by - 5):.1f}" text-anchor="middle" '
            f'font-size="10" font-weight="600" fill="{_SVG_TITLE}">{val:.1f}</text>'
        )
        parts.append(
            f'  <text x="{cx:.1f}" y="{h - 16}" text-anchor="middle" '
            f'font-size="11" fill="{_SVG_LABEL}">{_esc(label)}</text>'
        )

    parts.append("</svg>")
    return "\n".join(parts)


def render_svg_roofline_plot(
    ceiling: RooflineCeiling | None,
    points: Sequence[WorkloadRooflinePoint] = (),
    *,
    title: str = "Empirical Williams Roofline",
    width: int = 720,
    height: int = 290,
) -> str:
    """Render a log-log SVG Roofline ceiling curve with optional workload scatter points."""
    if ceiling is None:
        return render_svg_empty_state("No stress or topology ceiling available", title=title)

    w = max(360, int(width))
    h = max(200, int(height))
    pad_l, pad_r, pad_t, pad_b = 64, 28, 52, 44
    plot_w = w - pad_l - pad_r
    plot_h = h - pad_t - pad_b

    curve = sample_roofline_curve(
        ceiling,
        min_intensity=0.0625,
        max_intensity=64.0,
        num_points=25,
    )

    x_min_log = math.log10(0.05)
    x_max_log = math.log10(80.0)
    y_max = max(
        ceiling.peak_compute_gflops * 1.25,
        max((pt.attained_gflops * 1.2 for pt in points), default=1.0),
    )
    y_min = max(0.1, ceiling.peak_compute_gflops * 0.005)
    y_min_log = math.log10(y_min)
    y_max_log = math.log10(max(y_min * 10.0, y_max))

    def _px(ai: float) -> float:
        lx = math.log10(max(0.05, min(80.0, ai)))
        frac = (lx - x_min_log) / (x_max_log - x_min_log)
        return pad_l + frac * plot_w

    def _py(gflops: float) -> float:
        ly = math.log10(max(y_min, min(y_max, gflops)))
        frac = (ly - y_min_log) / (y_max_log - y_min_log)
        return pad_t + plot_h * (1.0 - frac)

    poly_coords = " ".join(f"{_px(ai):.1f},{_py(gf):.1f}" for ai, gf in curve)
    ridge_x = _px(ceiling.ridge_point_flops_per_byte)
    sub_lbl = (
        f"Peak={ceiling.peak_compute_gflops:.1f} GF/s | "
        f"BW={ceiling.peak_bandwidth_gbps:.1f} GB/s | "
        f"Ridge={ceiling.ridge_point_flops_per_byte:.2f} FLOP/B"
    )

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" '
        f'role="img" aria-label="{_esc(title)}" class="kshar-svg">',
        f'  <rect x="0" y="0" width="{w}" height="{h}" rx="8" '
        f'fill="{_SVG_BG}" stroke="{_SVG_BORDER}" stroke-width="1"/>',
        f'  <text x="18" y="26" font-size="13" font-weight="600" '
        f'fill="{_SVG_TITLE}">{_esc(title)}</text>',
        f'  <text x="{w - 18}" y="26" text-anchor="end" font-size="11" '
        f'fill="{_SVG_SUB}">{_esc(sub_lbl)}</text>',
    ]
    for ai_tick in (0.1, 0.5, 1.0, 4.0, 16.0, 64.0):
        tx = _px(ai_tick)
        parts.append(
            f'  <line x1="{tx:.1f}" y1="{pad_t}" x2="{tx:.1f}" y2="{pad_t + plot_h}" '
            f'stroke="{_SVG_GRID}"/>'
        )
        parts.append(
            f'  <text x="{tx:.1f}" y="{h - 18}" text-anchor="middle" '
            f'font-size="10" fill="{_SVG_SUB}">{ai_tick:g}</text>'
        )
    parts.append(
        f'  <line x1="{ridge_x:.1f}" y1="{pad_t}" x2="{ridge_x:.1f}" y2="{pad_t + plot_h}" '
        'stroke="#52525b" stroke-dasharray="4 3"/>'
    )
    parts.append(
        f'  <polyline fill="none" stroke="#34d399" stroke-width="2" points="{poly_coords}"/>'
    )
    for pt in points:
        px = _px(pt.arithmetic_intensity)
        py = _py(pt.attained_gflops)
        dot_color = "#60a5fa" if pt.regime == "compute_bound" else "#fbbf24"
        tip = f"{pt.name}: {pt.attained_gflops:.2f} GFLOP/s @ AI={pt.arithmetic_intensity:.2f}"
        parts.append(
            f'  <circle cx="{px:.1f}" cy="{py:.1f}" r="5" fill="{dot_color}" '
            f'stroke="{_SVG_BG}" stroke-width="1.5"><title>{_esc(tip)}</title></circle>'
        )
        parts.append(
            f'  <text x="{px + 7:.1f}" y="{py + 3:.1f}" font-size="10" '
            f'fill="{_SVG_LABEL}">{_esc(_truncate(pt.name, 16))}</text>'
        )
    parts.append(
        f'  <text x="{pad_l + plot_w // 2}" y="{h - 4}" text-anchor="middle" '
        f'font-size="10" fill="{_SVG_SUB}">Arithmetic Intensity (FLOP/Byte)</text>'
    )
    parts.append("</svg>")
    return "\n".join(parts)


def render_svg_sensitivity_bars(
    ml_results: Sequence[Mapping[str, Any]],
    *,
    title: str = "Layer Fault-Sensitivity Ranking",
    max_bars: int = 12,
    width: int = 720,
) -> str:
    """Render horizontal SVG bars comparing normalized layer sensitivity scores."""
    items = sorted(
        ml_results,
        key=lambda row: _finite(row.get("sensitivity_score"), 0.0),
        reverse=True,
    )[: max(1, max_bars)]
    if not items:
        return render_svg_empty_state("No ML layer sensitivity results present", title=title)

    w = max(360, int(width))
    row_h = 28
    pad_t, pad_b, label_w, right_pad = 48, 22, 190, 90
    h = pad_t + pad_b + len(items) * row_h
    bar_area_w = max(80, w - label_w - right_pad)
    peak = max((_finite(it.get("sensitivity_score"), 0.0) for it in items), default=1.0)
    scale = max(1e-9, peak)

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" '
        f'role="img" aria-label="{_esc(title)}" class="kshar-svg">',
        f'  <rect x="0" y="0" width="{w}" height="{h}" rx="8" '
        f'fill="{_SVG_BG}" stroke="{_SVG_BORDER}" stroke-width="1"/>',
        f'  <text x="18" y="26" font-size="13" font-weight="600" '
        f'fill="{_SVG_TITLE}">{_esc(title)}</text>',
    ]
    for idx, item in enumerate(items):
        name = _truncate(str(item.get("target_name", "layer")), 24)
        score = _finite(item.get("sensitivity_score"), 0.0)
        ratio = max(0.0, min(1.0, score / scale))
        bw = max(2.0, ratio * bar_area_w)
        y = pad_t + idx * row_h
        fill = _severity_color(ratio)
        parts.append(
            f'  <text x="{label_w - 10}" y="{y + 15}" text-anchor="end" '
            f'font-size="11" fill="{_SVG_LABEL}">{_esc(name)}</text>'
        )
        parts.append(
            f'  <rect x="{label_w}" y="{y + 3}" width="{bar_area_w}" height="18" '
            f'rx="3" fill="{_SVG_TRACK}"/>'
        )
        parts.append(
            f'  <rect x="{label_w}" y="{y + 3}" width="{bw:.1f}" height="18" '
            f'rx="3" fill="{fill}"><title>{_esc(name)}: {score:.4f}</title></rect>'
        )
        parts.append(
            f'  <text x="{label_w + bar_area_w + 8}" y="{y + 15}" '
            f'font-size="11" font-weight="600" fill="{_SVG_TITLE}">{score:.4f}</text>'
        )
    parts.append("</svg>")
    return "\n".join(parts)


def render_svg_drift_heatmap(
    ml_results: Sequence[Mapping[str, Any]],
    *,
    title: str = "Layer Numerical Drift Matrix",
    max_rows: int = 10,
    width: int = 720,
) -> str:
    """Render an SVG multi-metric heatmap over layer sensitivity and drift metrics."""
    items = sorted(
        ml_results,
        key=lambda row: _finite(row.get("sensitivity_score"), 0.0),
        reverse=True,
    )[: max(1, max_rows)]
    if not items:
        return render_svg_empty_state("No ML drift records available", title=title)

    cols = [
        ("Sensitivity", "sensitivity_score"),
        ("Rel L2", "mean_relative_l2"),
        ("Cos Drop", "min_cosine_similarity"),
        ("NaN Rate", "non_finite_rate"),
    ]
    w = max(420, int(width))
    label_w = 190
    pad_t, pad_b, row_h = 62, 18, 28
    cell_w = float(w - label_w - 20) / float(len(cols))
    h = pad_t + pad_b + len(items) * row_h

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" '
        f'role="img" aria-label="{_esc(title)}" class="kshar-svg">',
        f'  <rect x="0" y="0" width="{w}" height="{h}" rx="8" '
        f'fill="{_SVG_BG}" stroke="{_SVG_BORDER}" stroke-width="1"/>',
        f'  <text x="18" y="26" font-size="13" font-weight="600" '
        f'fill="{_SVG_TITLE}">{_esc(title)}</text>',
    ]
    for c_idx, (col_lbl, _) in enumerate(cols):
        cx = label_w + (c_idx + 0.5) * cell_w
        parts.append(
            f'  <text x="{cx:.1f}" y="48" text-anchor="middle" '
            f'font-size="11" font-weight="500" fill="{_SVG_LABEL}">{_esc(col_lbl)}</text>'
        )

    for r_idx, item in enumerate(items):
        y = pad_t + r_idx * row_h
        name = _truncate(str(item.get("target_name", "layer")), 24)
        parts.append(
            f'  <text x="{label_w - 10}" y="{y + 17}" text-anchor="end" '
            f'font-size="11" fill="{_SVG_LABEL}">{_esc(name)}</text>'
        )
        for c_idx, (_, key) in enumerate(cols):
            raw_v = _finite(item.get(key), 0.0)
            adj_v = 1.0 - raw_v if key == "min_cosine_similarity" else raw_v
            intensity = max(0.0, min(1.0, adj_v))
            bg = "#3b181c" if intensity >= 0.5 else ("#352915" if intensity >= 0.15 else "#192638")
            fg = "#fca5a5" if intensity >= 0.5 else ("#fcd34d" if intensity >= 0.15 else "#93c5fd")
            x = label_w + c_idx * cell_w + 2.0
            parts.append(
                f'  <rect x="{x:.1f}" y="{y + 2}" width="{cell_w - 4.0:.1f}" height="22" '
                f'rx="3" fill="{bg}"/>'
            )
            parts.append(
                f'  <text x="{x + (cell_w - 4.0) * 0.5:.1f}" y="{y + 17}" '
                f'text-anchor="middle" font-size="11" fill="{fg}">{raw_v:.4f}</text>'
            )
    parts.append("</svg>")
    return "\n".join(parts)
