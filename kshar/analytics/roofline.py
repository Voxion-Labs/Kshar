# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Empirical Williams Roofline compute and memory-bandwidth performance modeling."""

from __future__ import annotations

import math
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from typing import Any

from kshar import core_available, require_core
from kshar.exceptions import KsharValidationError


@dataclass(frozen=True, slots=True)
class RooflineCeiling:
    """Hardware compute and memory-bandwidth upper-bound ceilings for Roofline analysis."""

    peak_compute_gflops: float
    peak_bandwidth_gbps: float
    ridge_point_flops_per_byte: float
    source: str


@dataclass(frozen=True, slots=True)
class WorkloadRooflinePoint:
    """Evaluated workload coordinates, Roofline efficiency, and bottleneck classification."""

    name: str
    flops: float
    bytes_moved: float
    elapsed_sec: float
    arithmetic_intensity: float
    attained_gflops: float
    attained_bandwidth_gbps: float
    theoretical_max_gflops: float
    efficiency: float
    regime: str
    headroom_factor: float


def build_roofline_ceiling(
    *,
    peak_compute_gflops: float,
    peak_bandwidth_gbps: float,
    source: str = "custom",
) -> RooflineCeiling:
    """Validate hardware ceilings and compute the Roofline ridge point."""
    if peak_compute_gflops <= 0.0 or not math.isfinite(peak_compute_gflops):
        raise KsharValidationError("peak_compute_gflops must be finite and > 0")
    if peak_bandwidth_gbps <= 0.0 or not math.isfinite(peak_bandwidth_gbps):
        raise KsharValidationError("peak_bandwidth_gbps must be finite and > 0")
    ridge = float(peak_compute_gflops) / float(peak_bandwidth_gbps)
    return RooflineCeiling(
        peak_compute_gflops=float(peak_compute_gflops),
        peak_bandwidth_gbps=float(peak_bandwidth_gbps),
        ridge_point_flops_per_byte=ridge,
        source=source,
    )


def estimate_topology_ceiling() -> RooflineCeiling:
    """Estimate conservative fallback Roofline ceilings from host CPU topology."""
    if core_available():
        core = require_core()
        topo = core.probe_topology()
        cores = max(1, int(topo.physical_cores or topo.logical_cores))
        simd_lanes = 8.0 if bool(topo.has_avx2) else (4.0 if bool(topo.has_neon) else 2.0)
        freq_ghz = 3.0
        peak_gflops = float(cores) * freq_ghz * simd_lanes * 2.0
        peak_bw = float(max(1, int(topo.numa_nodes or 1))) * 32.0
        return build_roofline_ceiling(
            peak_compute_gflops=peak_gflops,
            peak_bandwidth_gbps=peak_bw,
            source="topology_estimate",
        )
    return build_roofline_ceiling(
        peak_compute_gflops=64.0,
        peak_bandwidth_gbps=32.0,
        source="topology_estimate",
    )


def _extract_stress_fields(item: Any) -> tuple[str, float, float, float]:
    if isinstance(item, Mapping):
        kind = str(item.get("kind", ""))
        ops = float(item.get("total_ops", 0.0))
        elapsed_ns = float(item.get("elapsed_ns", 0.0))
        bw_gbps = float(item.get("gib_per_sec", item.get("bandwidth_gbps", 0.0)))
        return kind, ops, elapsed_ns, bw_gbps
    kind = str(getattr(item, "kind", ""))
    ops = float(getattr(item, "total_ops", 0.0))
    elapsed_ns = float(getattr(item, "elapsed_ns", 0.0))
    bw_gbps = float(getattr(item, "gib_per_sec", getattr(item, "bandwidth_gbps", 0.0)))
    return kind, ops, elapsed_ns, bw_gbps


def ceiling_from_stress_records(
    records: Sequence[Any],
    *,
    flops_per_simd_op: float = 2.0,
) -> RooflineCeiling:
    """Derive empirical Roofline ceilings from Kshar stress-kernel measurements."""
    if flops_per_simd_op <= 0.0:
        raise KsharValidationError("flops_per_simd_op must be strictly positive")

    fallback = estimate_topology_ceiling()
    peak_bw = 0.0
    peak_compute = 0.0

    for rec in records:
        kind, ops, elapsed_ns, bw_gbps = _extract_stress_fields(rec)
        if kind in ("memory_bandwidth", "cache_ladder") and bw_gbps > peak_bw:
            peak_bw = bw_gbps
        if kind == "simd_throughput" and ops > 0.0 and elapsed_ns > 0.0:
            gflops = (ops * flops_per_simd_op) / elapsed_ns
            peak_compute = max(peak_compute, gflops)

    resolved_bw = peak_bw if peak_bw > 0.0 else fallback.peak_bandwidth_gbps
    resolved_compute = peak_compute if peak_compute > 0.0 else fallback.peak_compute_gflops
    src = "empirical" if (peak_bw > 0.0 or peak_compute > 0.0) else fallback.source
    return build_roofline_ceiling(
        peak_compute_gflops=resolved_compute,
        peak_bandwidth_gbps=resolved_bw,
        source=src,
    )


def evaluate_roofline_point(
    ceiling: RooflineCeiling,
    *,
    name: str,
    flops: float,
    bytes_moved: float,
    elapsed_sec: float,
) -> WorkloadRooflinePoint:
    """Map an executed kernel or ML layer onto the hardware Roofline model."""
    if not name.strip():
        raise KsharValidationError("Workload name must be non-empty")
    if flops < 0.0 or not math.isfinite(flops):
        raise KsharValidationError("flops must be finite and >= 0")
    if bytes_moved <= 0.0 or not math.isfinite(bytes_moved):
        raise KsharValidationError("bytes_moved must be finite and > 0")
    if elapsed_sec <= 0.0 or not math.isfinite(elapsed_sec):
        raise KsharValidationError("elapsed_sec must be finite and > 0")

    intensity = float(flops) / float(bytes_moved)
    attained_gflops = float(flops) / (float(elapsed_sec) * 1e9)
    attained_bw = float(bytes_moved) / (float(elapsed_sec) * 1e9)
    theoretical_max = min(ceiling.peak_compute_gflops, intensity * ceiling.peak_bandwidth_gbps)
    efficiency = (attained_gflops / theoretical_max) if theoretical_max > 0.0 else 0.0
    regime = "memory_bound" if intensity < ceiling.ridge_point_flops_per_byte else "compute_bound"
    headroom = (theoretical_max / attained_gflops) if attained_gflops > 0.0 else math.inf

    return WorkloadRooflinePoint(
        name=name,
        flops=float(flops),
        bytes_moved=float(bytes_moved),
        elapsed_sec=float(elapsed_sec),
        arithmetic_intensity=intensity,
        attained_gflops=attained_gflops,
        attained_bandwidth_gbps=attained_bw,
        theoretical_max_gflops=theoretical_max,
        efficiency=efficiency,
        regime=regime,
        headroom_factor=headroom,
    )


def sample_roofline_curve(
    ceiling: RooflineCeiling,
    *,
    min_intensity: float = 0.0625,
    max_intensity: float = 256.0,
    num_points: int = 33,
) -> tuple[tuple[float, float], ...]:
    """Sample log-spaced ``(arithmetic_intensity, attainable_gflops)`` coordinates."""
    if min_intensity <= 0.0 or max_intensity <= min_intensity:
        raise KsharValidationError("Expected 0 < min_intensity < max_intensity")
    if num_points < 2:
        raise KsharValidationError("num_points must be >= 2")

    log_lo = math.log2(min_intensity)
    log_hi = math.log2(max_intensity)
    step = (log_hi - log_lo) / float(num_points - 1)
    coords: list[tuple[float, float]] = []
    for idx in range(num_points):
        intensity = 2.0 ** (log_lo + float(idx) * step)
        attainable = min(ceiling.peak_compute_gflops, intensity * ceiling.peak_bandwidth_gbps)
        coords.append((intensity, attainable))
    return tuple(coords)
