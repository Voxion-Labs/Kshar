# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Sample Python metric-probe plugin checking numerical drift and ULP thresholds."""

from __future__ import annotations

import math
import time
from collections.abc import Mapping
from typing import Any

from numpy.typing import NDArray

from kshar.exceptions import KsharPluginError
from kshar.ml import (
    compute_numerical_drift,
    compute_softmax_kl_divergence,
    compute_topk_flip_rate,
)
from kshar.plugins import (
    MetricProbePlugin,
    PluginContext,
    PluginExecutionResult,
    PluginMetadata,
    compute_array_digest_u64,
)


class DriftThresholdMetricPlugin(MetricProbePlugin):
    """Evaluates L2/ULP/KL drift and flags threshold violations against baseline tensors."""

    _META = PluginMetadata(
        plugin_id="voxion.drift_threshold_metric",
        name="Numerical Drift Threshold Metric",
        version="1.0.0",
        author="Voxion Labs",
        kind="metric_probe",
        description="Checks relative L2, ULP distance, non-finite counts, and optional KL limits.",
        capabilities=("relative_l2", "ulp_distance", "softmax_kl", "topk_flip"),
    )

    @property
    def metadata(self) -> PluginMetadata:
        return self._META

    def validate_config(self, params: Mapping[str, Any]) -> None:
        max_rel = float(params.get("max_relative_l2", 0.05))
        max_ulp = int(params.get("max_ulp_distance", 1024))
        max_kl = params.get("max_kl_divergence")
        if max_rel < 0.0:
            raise KsharPluginError("max_relative_l2 must be >= 0.0")
        if max_ulp < 0:
            raise KsharPluginError("max_ulp_distance must be >= 0")
        if max_kl is not None and float(max_kl) < 0.0:
            raise KsharPluginError("max_kl_divergence must be >= 0.0")

    def evaluate_metric(
        self,
        baseline: NDArray[Any],
        perturbed: NDArray[Any],
        ctx: PluginContext,
    ) -> PluginExecutionResult:
        t0 = time.perf_counter_ns()
        self.validate_config(ctx.params)

        max_rel_l2 = float(ctx.params.get("max_relative_l2", 0.05))
        max_ulp = int(ctx.params.get("max_ulp_distance", 1024))
        allow_nf = bool(ctx.params.get("allow_non_finite", False))
        max_kl_raw = ctx.params.get("max_kl_divergence")

        drift = compute_numerical_drift(baseline, perturbed)
        violations: list[str] = []

        if not allow_nf and drift.new_non_finite_count > 0:
            violations.append(f"new_non_finite_count={drift.new_non_finite_count}")
        if not math.isfinite(drift.relative_l2) or drift.relative_l2 > max_rel_l2:
            violations.append(f"relative_l2={drift.relative_l2:.6g} > {max_rel_l2:.6g}")
        if drift.max_ulp_distance > max_ulp:
            violations.append(f"max_ulp_distance={drift.max_ulp_distance} > {max_ulp}")

        kl_val: float | None = None
        top1_flip: float | None = None
        if max_kl_raw is not None and baseline.ndim >= 1 and baseline.shape[-1] >= 2:
            kl_val = compute_softmax_kl_divergence(baseline, perturbed, axis=-1)
            top1_flip = compute_topk_flip_rate(baseline, perturbed, k=1, axis=-1)
            if not math.isfinite(kl_val) or kl_val > float(max_kl_raw):
                violations.append(f"kl_divergence={kl_val:.6g} > {float(max_kl_raw):.6g}")

        passed = len(violations) == 0
        elapsed = max(1, time.perf_counter_ns() - t0)
        metric_val = drift.relative_l2 if math.isfinite(drift.relative_l2) else float("inf")

        return PluginExecutionResult(
            plugin_id=self._META.plugin_id,
            kind=self._META.kind,
            runtime="python",
            ops_completed=int(drift.total_elements),
            bytes_touched=int(baseline.nbytes + perturbed.nbytes),
            elapsed_ns=elapsed,
            digest=compute_array_digest_u64(perturbed),
            metric_value=metric_val,
            details={
                "passed": passed,
                "violations": violations,
                "relative_l2": drift.relative_l2,
                "l2_error": drift.l2_error,
                "cosine_similarity": drift.cosine_similarity,
                "max_ulp_distance": drift.max_ulp_distance,
                "new_non_finite_count": drift.new_non_finite_count,
                "kl_divergence": kl_val,
                "top1_flip_rate": top1_flip,
            },
        )


def create_plugin() -> MetricProbePlugin:
    """Plugin factory entrypoint loaded by ``kshar.plugins.PluginManager``."""
    return DriftThresholdMetricPlugin()
