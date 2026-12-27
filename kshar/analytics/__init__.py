# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Analytics engine: tail-latency jitter, Roofline modeling, diffing, and exporters."""

from __future__ import annotations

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
    "RooflineCeiling",
    "WorkloadRooflinePoint",
    "analyze_jitter",
    "build_roofline_ceiling",
    "ceiling_from_stress_records",
    "compare_jitter_distributions",
    "compute_tail_amplification",
    "estimate_topology_ceiling",
    "evaluate_roofline_point",
    "histogram_from_hdr_summary",
    "sample_roofline_curve",
]
