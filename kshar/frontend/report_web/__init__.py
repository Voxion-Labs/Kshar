# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Static Zero-JS HTML5 and inline SVG telemetry report builder exports."""

from __future__ import annotations

from kshar.frontend.report_web.builder import (
    StaticReportConfig,
    build_static_report_html,
    write_static_report,
)
from kshar.frontend.report_web.svg_charts import (
    SvgBarDatum,
    render_svg_drift_heatmap,
    render_svg_empty_state,
    render_svg_latency_histogram,
    render_svg_roofline_plot,
    render_svg_sensitivity_bars,
)

__all__ = [
    "StaticReportConfig",
    "SvgBarDatum",
    "build_static_report_html",
    "render_svg_drift_heatmap",
    "render_svg_empty_state",
    "render_svg_latency_histogram",
    "render_svg_roofline_plot",
    "render_svg_sensitivity_bars",
    "write_static_report",
]
