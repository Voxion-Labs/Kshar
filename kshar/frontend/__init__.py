# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Pure-Python frontend subpackages for TUI dashboards and static HTML/SVG reports."""

from __future__ import annotations

from kshar.frontend.tui import (
    DashboardSnapshot,
    TuiMonitorApp,
    build_dashboard_snapshot,
    inspect_diff_panel,
    inspect_events_panel,
    inspect_jitter_panel,
    inspect_report_detail,
    inspect_report_diff,
    render_box,
    render_data_table,
    render_key_value_table,
    render_live_dashboard,
    render_progress_bar,
    render_report_dashboard,
    render_sparkline,
)

__all__ = [
    "DashboardSnapshot",
    "TuiMonitorApp",
    "build_dashboard_snapshot",
    "inspect_diff_panel",
    "inspect_events_panel",
    "inspect_jitter_panel",
    "inspect_report_detail",
    "inspect_report_diff",
    "render_box",
    "render_data_table",
    "render_key_value_table",
    "render_live_dashboard",
    "render_progress_bar",
    "render_report_dashboard",
    "render_sparkline",
]
