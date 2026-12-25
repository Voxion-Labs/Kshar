# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Deterministic Monte Carlo SDC sweeps, Wilson intervals, and Cartesian matrix runs."""

from __future__ import annotations

import math
from collections.abc import Sequence
from dataclasses import dataclass
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import core_available, require_core
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError
from kshar.ml.base_adapter import BaseModelAdapter, InjectionOutcome, inject_host_buffer
from kshar.ml.metrics import (
    NumericalDriftReport,
    compute_numerical_drift,
    compute_topk_flip_rate,
)
from kshar.ml.sensitivity import derive_trial_seed

_Z_95 = 1.959963984540054


@dataclass(frozen=True, slots=True)
class ConfidenceInterval:
    """Two-sided 95% confidence interval with sample count."""

    estimate: float
    lower: float
    upper: float
    half_width: float
    samples: int


@dataclass(frozen=True, slots=True)
class MonteCarloConfig:
    """Stopping criteria and fault-injection bounds for Monte Carlo SDC sweeps."""

    trials: int = 32
    min_trials: int = 8
    target_ci_halfwidth: float | None = None
    region: Any = "exponent"
    bits_per_element: int = 1
    injection_rate: float = 0.0
    target_count: int = 1
    base_seed: int = DEFAULT_SEED
    kl_axis: int = -1
    topk: int = 1

    def __post_init__(self) -> None:
        if self.trials < 1:
            raise KsharValidationError("trials must be >= 1")
        if self.min_trials < 1 or self.min_trials > self.trials:
            raise KsharValidationError("min_trials must satisfy 1 <= min_trials <= trials")
        if self.target_ci_halfwidth is not None and self.target_ci_halfwidth <= 0.0:
            raise KsharValidationError("target_ci_halfwidth must be strictly positive")
        if self.bits_per_element < 1 or self.bits_per_element > 64:
            raise KsharValidationError("bits_per_element must be in [1, 64]")
        if self.injection_rate < 0.0 or self.injection_rate > 1.0:
            raise KsharValidationError("injection_rate must be in [0.0, 1.0]")
        if self.target_count < 0:
            raise KsharValidationError("target_count must be >= 0")
        if self.injection_rate == 0.0 and self.target_count == 0:
            raise KsharValidationError("Either injection_rate > 0 or target_count >= 1 is required")


@dataclass(frozen=True, slots=True)
class MonteCarloSummary:
    """Aggregated Monte Carlo SDC statistics, percentiles, and 95% confidence intervals."""

    target_name: str
    region: str
    trials_executed: int
    converged_early: bool
    mean_relative_l2: float
    std_relative_l2: float
    p50_relative_l2: float
    p95_relative_l2: float
    p99_relative_l2: float
    relative_l2_ci95: ConfidenceInterval
    non_finite_count: int
    non_finite_rate_ci95: ConfidenceInterval
    mean_topk_flip_rate: float | None
    mean_latency_ns: float
    p99_latency_ns: float
    total_bits_flipped: int
    outcomes: tuple[InjectionOutcome, ...]


def wilson_score_interval(successes: int, total: int, z: float = _Z_95) -> ConfidenceInterval:
    """Compute bounded Wilson score confidence interval for a binomial proportion."""
    if total <= 0 or successes < 0 or successes > total:
        raise KsharValidationError("wilson_score_interval requires 0 <= successes <= total > 0")

    n = float(total)
    p = float(successes) / n
    z2 = z * z
    denom = 1.0 + z2 / n
    center = (p + z2 / (2.0 * n)) / denom
    margin = (z * math.sqrt((p * (1.0 - p)) / n + z2 / (4.0 * n * n))) / denom
    lo = max(0.0, center - margin)
    hi = min(1.0, center + margin)
    return ConfidenceInterval(
        estimate=p,
        lower=lo,
        upper=hi,
        half_width=0.5 * (hi - lo),
        samples=total,
    )


def normal_mean_ci95(values: Sequence[float], z: float = _Z_95) -> ConfidenceInterval:
    """Compute 95% normal-approximation confidence interval for finite sample mean."""
    n = len(values)
    if n == 0:
        return ConfidenceInterval(
            estimate=math.nan,
            lower=math.nan,
            upper=math.nan,
            half_width=math.nan,
            samples=0,
        )
    mean = math.fsum(values) / float(n)
    if n == 1:
        return ConfidenceInterval(
            estimate=mean,
            lower=mean,
            upper=mean,
            half_width=0.0,
            samples=1,
        )
    sq_sum = math.fsum((x - mean) * (x - mean) for x in values)
    std = math.sqrt(sq_sum / float(n - 1))
    half = z * (std / math.sqrt(float(n)))
    return ConfidenceInterval(
        estimate=mean,
        lower=mean - half,
        upper=mean + half,
        half_width=half,
        samples=n,
    )


def summarize_latencies_ns(latencies_ns: Sequence[int]) -> dict[str, int | float] | None:
    """Summarize nanosecond latencies using C++20 HdrHistogram when available."""
    if not latencies_ns:
        return None
    if core_available():
        core = require_core()
        hist = core.HdrHistogram(core.HdrHistogramConfig(1, 3_600_000_000_000, 3))
        for ns in latencies_ns:
            hist.record(max(1, int(ns)))
        summary = hist.summarize()
        return {
            "total_count": int(summary.total_count),
            "min_value": int(summary.min_value),
            "max_value": int(summary.max_value),
            "mean": float(summary.mean),
            "stddev": float(summary.stddev),
            "p50": float(summary.p50),
            "p95": float(summary.p95),
            "p99": float(summary.p99),
            "p99_9": float(summary.p99_9),
            "p99_99": float(summary.p99_99),
        }
    lat_arr = np.asarray(latencies_ns, dtype=np.float64)
    return {
        "total_count": int(lat_arr.size),
        "min_value": int(np.min(lat_arr)),
        "max_value": int(np.max(lat_arr)),
        "mean": float(np.mean(lat_arr)),
        "stddev": float(np.std(lat_arr)),
        "p50": float(np.percentile(lat_arr, 50.0)),
        "p95": float(np.percentile(lat_arr, 95.0)),
        "p99": float(np.percentile(lat_arr, 99.0)),
    }


def _summarize_trials(
    *,
    target_name: str,
    region_label: str,
    rel_l2_values: Sequence[float],
    flip_values: Sequence[float],
    latencies_ns: Sequence[int],
    non_finite_count: int,
    trials_executed: int,
    converged_early: bool,
    outcomes: Sequence[InjectionOutcome],
) -> MonteCarloSummary:
    if rel_l2_values:
        arr = np.asarray(rel_l2_values, dtype=np.float64)
        mean_rel = float(np.mean(arr))
        std_rel = float(np.std(arr, ddof=1)) if len(rel_l2_values) > 1 else 0.0
        p50 = float(np.percentile(arr, 50.0))
        p95 = float(np.percentile(arr, 95.0))
        p99 = float(np.percentile(arr, 99.0))
    else:
        mean_rel = math.nan
        std_rel = math.nan
        p50 = math.nan
        p95 = math.nan
        p99 = math.nan

    rel_ci = normal_mean_ci95(rel_l2_values)
    nf_ci = wilson_score_interval(non_finite_count, trials_executed)
    mean_flip = (math.fsum(flip_values) / float(len(flip_values))) if flip_values else None

    hdr_dict = summarize_latencies_ns(latencies_ns)
    if hdr_dict is not None:
        mean_lat = float(hdr_dict["mean"])
        p99_lat = float(hdr_dict["p99"])
    else:
        mean_lat = 0.0
        p99_lat = 0.0

    total_bits = sum(o.bits_flipped for o in outcomes)
    return MonteCarloSummary(
        target_name=target_name,
        region=region_label,
        trials_executed=trials_executed,
        converged_early=converged_early,
        mean_relative_l2=mean_rel,
        std_relative_l2=std_rel,
        p50_relative_l2=p50,
        p95_relative_l2=p95,
        p99_relative_l2=p99,
        relative_l2_ci95=rel_ci,
        non_finite_count=non_finite_count,
        non_finite_rate_ci95=nf_ci,
        mean_topk_flip_rate=mean_flip,
        mean_latency_ns=mean_lat,
        p99_latency_ns=p99_lat,
        total_bits_flipped=total_bits,
        outcomes=tuple(outcomes),
    )


def run_tensor_monte_carlo(
    tensor: NDArray[Any],
    config: MonteCarloConfig | None = None,
    *,
    target_name: str = "tensor",
    region_tag: int = 0,
) -> MonteCarloSummary:
    """Run reversible Monte Carlo bit-flip trials directly against a NumPy tensor."""
    cfg = config if config is not None else MonteCarloConfig()
    baseline = np.array(tensor, copy=True)
    if baseline.size == 0:
        raise KsharValidationError("run_tensor_monte_carlo requires a non-empty tensor")

    rel_l2_vals: list[float] = []
    latencies: list[int] = []
    outcomes: list[InjectionOutcome] = []
    non_finite_count = 0
    converged = False

    for trial_idx in range(cfg.trials):
        seed = derive_trial_seed(cfg.base_seed, 0, trial_idx, region_tag)
        try:
            outcome = inject_host_buffer(
                tensor,
                target_name=target_name,
                region=cfg.region,
                bits_per_element=cfg.bits_per_element,
                injection_rate=cfg.injection_rate,
                target_count=cfg.target_count,
                seed=seed,
            )
            drift: NumericalDriftReport = compute_numerical_drift(baseline, tensor)
            outcomes.append(outcome)
            latencies.append(outcome.elapsed_ns)
            if drift.new_non_finite_count > 0 or not math.isfinite(drift.relative_l2):
                non_finite_count += 1
            else:
                rel_l2_vals.append(drift.relative_l2)
        finally:
            np.copyto(tensor, baseline)

        if cfg.target_ci_halfwidth is not None and (trial_idx + 1) >= cfg.min_trials:
            ci = wilson_score_interval(non_finite_count, trial_idx + 1)
            if ci.half_width <= cfg.target_ci_halfwidth:
                converged = True
                break

    return _summarize_trials(
        target_name=target_name,
        region_label=str(cfg.region),
        rel_l2_values=rel_l2_vals,
        flip_values=(),
        latencies_ns=latencies,
        non_finite_count=non_finite_count,
        trials_executed=len(outcomes),
        converged_early=converged,
        outcomes=outcomes,
    )


def run_model_monte_carlo(
    adapter: BaseModelAdapter,
    inputs: Any,
    target_name: str,
    config: MonteCarloConfig | None = None,
    *,
    region_tag: int = 0,
) -> MonteCarloSummary:
    """Run reversible Monte Carlo SDC trials on one named target inside a model adapter."""
    cfg = config if config is not None else MonteCarloConfig()
    adapter.restore_all()
    baseline = adapter.forward(inputs)
    if baseline.size == 0:
        raise KsharValidationError("Model forward returned an empty baseline output")

    can_flip = baseline.ndim >= 1 and baseline.shape[cfg.kl_axis] >= cfg.topk
    rel_l2_vals: list[float] = []
    flip_vals: list[float] = []
    latencies: list[int] = []
    outcomes: list[InjectionOutcome] = []
    non_finite_count = 0
    converged = False

    for trial_idx in range(cfg.trials):
        seed = derive_trial_seed(cfg.base_seed, 0, trial_idx, region_tag)
        try:
            outcome = adapter.inject_bitflips(
                target_name,
                region=cfg.region,
                bits_per_element=cfg.bits_per_element,
                injection_rate=cfg.injection_rate,
                target_count=cfg.target_count,
                seed=seed,
            )
            perturbed = adapter.forward(inputs)
            drift = compute_numerical_drift(baseline, perturbed)
            outcomes.append(outcome)
            latencies.append(outcome.elapsed_ns)
            if drift.new_non_finite_count > 0 or not math.isfinite(drift.relative_l2):
                non_finite_count += 1
            else:
                rel_l2_vals.append(drift.relative_l2)
            if can_flip:
                flip_vals.append(
                    compute_topk_flip_rate(baseline, perturbed, k=cfg.topk, axis=cfg.kl_axis)
                )
        finally:
            adapter.restore_target(target_name)

        if cfg.target_ci_halfwidth is not None and (trial_idx + 1) >= cfg.min_trials:
            ci = wilson_score_interval(non_finite_count, trial_idx + 1)
            if ci.half_width <= cfg.target_ci_halfwidth:
                converged = True
                break

    return _summarize_trials(
        target_name=target_name,
        region_label=str(cfg.region),
        rel_l2_values=rel_l2_vals,
        flip_values=flip_vals,
        latencies_ns=latencies,
        non_finite_count=non_finite_count,
        trials_executed=len(outcomes),
        converged_early=converged,
        outcomes=outcomes,
    )


def run_sweep_matrix(
    tensor: NDArray[Any],
    *,
    regions: Sequence[str] = ("mantissa", "exponent"),
    target_counts: Sequence[int] = (1, 4),
    trials_per_cell: int = 8,
    base_seed: int = DEFAULT_SEED,
    target_name: str = "tensor",
) -> tuple[MonteCarloSummary, ...]:
    """Execute a Cartesian matrix sweep across bit regions and k-shot target counts."""
    if not regions or not target_counts:
        raise KsharValidationError("regions and target_counts must be non-empty")

    results: list[MonteCarloSummary] = []
    cell_tag = 0
    for region_name in regions:
        for count in target_counts:
            cfg = MonteCarloConfig(
                trials=trials_per_cell,
                min_trials=min(4, trials_per_cell),
                region=region_name,
                target_count=int(count),
                injection_rate=0.0,
                base_seed=base_seed,
            )
            results.append(
                run_tensor_monte_carlo(
                    tensor,
                    config=cfg,
                    target_name=target_name,
                    region_tag=cell_tag,
                )
            )
            cell_tag += 1
    return tuple(results)
