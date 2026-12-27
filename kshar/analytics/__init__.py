# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Analytics engine: tail-latency jitter, Roofline modeling, diffing, and exporters."""

from __future__ import annotations

from kshar.analytics.diff import (
    MetricRegressionDelta,
    RegressionThresholds,
    ReportDiffResult,
    ReportInput,
    diff_reports,
    format_diff_markdown,
    normalize_report_input,
)
from kshar.analytics.exporters import (
    export_csv_summary,
    export_json,
    export_markdown_summary,
    export_prometheus_metrics,
)
from kshar.analytics.jitter import (
    JitterAnalysisReport,
    JitterQuantiles,
    analyze_jitter,
    compare_jitter_distributions,
    compute_tail_amplification,
    histogram_from_hdr_summary,
)
from kshar.analytics.roofline import (
    RooflineCeiling,
    WorkloadRooflinePoint,
    build_roofline_ceiling,
    ceiling_from_stress_records,
    estimate_topology_ceiling,
    evaluate_roofline_point,
    sample_roofline_curve,
)

__all__ = [
    "JitterAnalysisReport",
    "JitterQuantiles",
    "MetricRegressionDelta",
    "RegressionThresholds",
    "ReportDiffResult",
    "ReportInput",
    "RooflineCeiling",
    "WorkloadRooflinePoint",
    "analyze_jitter",
    "build_roofline_ceiling",
    "ceiling_from_stress_records",
    "compare_jitter_distributions",
    "compute_tail_amplification",
    "diff_reports",
    "estimate_topology_ceiling",
    "evaluate_roofline_point",
    "export_csv_summary",
    "export_json",
    "export_markdown_summary",
    "export_prometheus_metrics",
    "format_diff_markdown",
    "histogram_from_hdr_summary",
    "normalize_report_input",
    "sample_roofline_curve",
]
