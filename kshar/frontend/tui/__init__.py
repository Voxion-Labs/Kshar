# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Pure-Python terminal dashboard, widgets, and interactive inspector exports."""

from __future__ import annotations

from kshar.frontend.tui.dashboard import (
    DashboardSnapshot,
    build_dashboard_snapshot,
    render_live_dashboard,
    render_report_dashboard,
)
from kshar.frontend.tui.inspector import (
    VALID_INSPECTOR_SECTIONS,
    TuiMonitorApp,
    inspect_diff_panel,
    inspect_events_panel,
    inspect_jitter_panel,
    inspect_report_detail,
    inspect_report_diff,
)
from kshar.frontend.tui.widgets import (
    ANSI_BOLD,
    ANSI_CYAN,
    ANSI_DIM,
    ANSI_GREEN,
    ANSI_RED,
    ANSI_RESET,
    ANSI_YELLOW,
    pad_cell,
    render_box,
    render_data_table,
    render_key_value_table,
    render_progress_bar,
    render_sparkline,
    style_text,
    truncate_text,
    visible_length,
)

__all__ = [
    "ANSI_BOLD",
    "ANSI_CYAN",
    "ANSI_DIM",
    "ANSI_GREEN",
    "ANSI_RED",
    "ANSI_RESET",
    "ANSI_YELLOW",
    "VALID_INSPECTOR_SECTIONS",
    "DashboardSnapshot",
    "TuiMonitorApp",
    "build_dashboard_snapshot",
    "inspect_diff_panel",
    "inspect_events_panel",
    "inspect_jitter_panel",
    "inspect_report_detail",
    "inspect_report_diff",
    "pad_cell",
    "render_box",
    "render_data_table",
    "render_key_value_table",
    "render_live_dashboard",
    "render_progress_bar",
    "render_report_dashboard",
    "render_sparkline",
    "style_text",
    "truncate_text",
    "visible_length",
]
