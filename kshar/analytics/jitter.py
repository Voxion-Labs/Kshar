# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Tail-latency quantiles, RFC 3550 jitter, autocorrelation, and spike-isolation metrics."""

from __future__ import annotations

import math
from collections.abc import Mapping
from dataclasses import dataclass

import numpy as np
from numpy.typing import ArrayLike, NDArray

from kshar.exceptions import KsharValidationError


@dataclass(frozen=True, slots=True)
class JitterQuantiles:
    """Empirical quantile and robust spread distribution over nanosecond latencies."""

    count: int
    min_ns: float
    p50_ns: float
    p90_ns: float
    p95_ns: float
    p99_ns: float
    p99_9_ns: float
    max_ns: float
    iqr_ns: float
    mad_ns: float


@dataclass(frozen=True, slots=True)
class JitterAnalysisReport:
    """Comprehensive temporal stability, tail amplification, and outlier summary."""

    quantiles: JitterQuantiles
    mean_ns: float
    stddev_ns: float
    coefficient_of_variation: float
    tail_amplification_p99_p50: float
    tail_amplification_p999_p50: float
    mean_abs_delta_ns: float
    smoothed_rfc3550_jitter_ns: float
    lag1_autocorrelation: float
    spike_count: int
    spike_ratio: float
    spike_indices: tuple[int, ...]


def _validate_latency_array(samples_ns: ArrayLike) -> NDArray[np.float64]:
    arr = np.asarray(samples_ns, dtype=np.float64).ravel()
    if arr.size == 0:
        raise KsharValidationError("Latency sample array must be non-empty")
    if not np.all(np.isfinite(arr)):
        raise KsharValidationError("Latency samples must contain only finite values")
    if np.any(arr < 0.0):
        raise KsharValidationError("Latency samples must be non-negative")
    return arr


def compute_tail_amplification(p50_ns: float, tail_ns: float) -> float:
    """Return dimensionless tail-to-median inflation factor (``tail / p50``)."""
    if p50_ns < 0.0 or tail_ns < 0.0:
        raise KsharValidationError("Latency quantiles must be non-negative")
    if p50_ns == 0.0:
        return 1.0 if tail_ns == 0.0 else math.inf
    return float(tail_ns) / float(p50_ns)


def _compute_lag1_autocorrelation(arr: NDArray[np.float64], mean_val: float) -> float:
    if arr.size < 3:
        return 0.0
    centered = arr - mean_val
    denom = float(np.dot(centered, centered))
    if denom <= 0.0:
        return 0.0
    numer = float(np.dot(centered[:-1], centered[1:]))
    return max(-1.0, min(1.0, numer / denom))


def _compute_rfc3550_jitter(arr: NDArray[np.float64]) -> tuple[float, float]:
    if arr.size < 2:
        return 0.0, 0.0
    diffs = np.abs(np.diff(arr))
    mean_abs_delta = float(np.mean(diffs))
    jitter = 0.0
    for d in diffs:
        jitter += (float(d) - jitter) / 16.0
    return mean_abs_delta, jitter


def analyze_jitter(
    samples_ns: ArrayLike,
    *,
    mad_z_threshold: float = 4.5,
) -> JitterAnalysisReport:
    """Analyze empirical jitter, autocorrelation, tail amplification, and outlier spikes."""
    if mad_z_threshold <= 0.0:
        raise KsharValidationError("mad_z_threshold must be strictly positive")

    arr = _validate_latency_array(samples_ns)
    n = int(arr.size)

    p25, p50, p75, p90, p95, p99, p999 = (
        float(v) for v in np.percentile(arr, [25.0, 50.0, 75.0, 90.0, 95.0, 99.0, 99.9])
    )
    iqr = p75 - p25
    abs_dev = np.abs(arr - p50)
    mad = float(np.median(abs_dev))

    quantiles = JitterQuantiles(
        count=n,
        min_ns=float(np.min(arr)),
        p50_ns=p50,
        p90_ns=p90,
        p95_ns=p95,
        p99_ns=p99,
        p99_9_ns=p999,
        max_ns=float(np.max(arr)),
        iqr_ns=iqr,
        mad_ns=mad,
    )

    mean_ns = float(np.mean(arr))
    stddev_ns = float(np.std(arr, ddof=1)) if n > 1 else 0.0
    cov = (stddev_ns / mean_ns) if mean_ns > 0.0 else 0.0

    amp_99 = compute_tail_amplification(p50, p99)
    amp_999 = compute_tail_amplification(p50, p999)
    mean_delta, rfc_jitter = _compute_rfc3550_jitter(arr)
    lag1 = _compute_lag1_autocorrelation(arr, mean_ns)

    if mad > 0.0:
        modified_z = 0.6744897501960817 * (arr - p50) / mad
        spike_mask = modified_z > mad_z_threshold
    elif iqr > 0.0:
        upper_fence = p75 + 3.0 * iqr
        spike_mask = arr > upper_fence
    else:
        spike_mask = np.zeros(n, dtype=np.bool_)

    indices = tuple(int(i) for i in np.flatnonzero(spike_mask))
    spike_count = len(indices)

    return JitterAnalysisReport(
        quantiles=quantiles,
        mean_ns=mean_ns,
        stddev_ns=stddev_ns,
        coefficient_of_variation=cov,
        tail_amplification_p99_p50=amp_99,
        tail_amplification_p999_p50=amp_999,
        mean_abs_delta_ns=mean_delta,
        smoothed_rfc3550_jitter_ns=rfc_jitter,
        lag1_autocorrelation=lag1,
        spike_count=spike_count,
        spike_ratio=float(spike_count) / float(n),
        spike_indices=indices,
    )


def histogram_from_hdr_summary(summary: Mapping[str, int | float]) -> JitterQuantiles:
    """Convert a serialized ``hdr_summary`` report dictionary into ``JitterQuantiles``."""
    count = int(summary.get("total_count", 0))
    if count <= 0:
        raise KsharValidationError("hdr_summary total_count must be > 0")
    p50 = float(summary.get("p50", 0.0))
    p95 = float(summary.get("p95", p50))
    p99 = float(summary.get("p99", p95))
    return JitterQuantiles(
        count=count,
        min_ns=float(summary.get("min_value", 0.0)),
        p50_ns=p50,
        p90_ns=0.5 * (p50 + p95),
        p95_ns=p95,
        p99_ns=p99,
        p99_9_ns=float(summary.get("p99_9", p99)),
        max_ns=float(summary.get("max_value", p99)),
        iqr_ns=max(0.0, p95 - p50),
        mad_ns=0.0,
    )


def compare_jitter_distributions(
    baseline_ns: ArrayLike,
    candidate_ns: ArrayLike,
) -> tuple[JitterAnalysisReport, JitterAnalysisReport, float]:
    """Compare two latency series and return reports plus exact 1-Wasserstein distance (ns)."""
    b_rep = analyze_jitter(baseline_ns)
    c_rep = analyze_jitter(candidate_ns)

    u = np.sort(_validate_latency_array(baseline_ns))
    v = np.sort(_validate_latency_array(candidate_ns))
    merged = np.sort(np.concatenate((u, v)))
    if merged.size < 2:
        return b_rep, c_rep, float(abs(u[0] - v[0]))

    deltas = np.diff(merged)
    mids = merged[:-1] + 0.5 * deltas
    cdf_u = np.searchsorted(u, mids, side="right").astype(np.float64) / float(u.size)
    cdf_v = np.searchsorted(v, mids, side="right").astype(np.float64) / float(v.size)
    wasserstein = float(np.sum(np.abs(cdf_u - cdf_v) * deltas))
    return b_rep, c_rep, wasserstein
