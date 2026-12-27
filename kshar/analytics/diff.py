# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Cross-run regression diffing across latency, stress throughput, fault, and ML metrics."""

from __future__ import annotations

import json
import math
from collections.abc import Mapping
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from kshar.campaigns.runner import CampaignExecutionResult
from kshar.exceptions import KsharValidationError

ReportInput = CampaignExecutionResult | Mapping[str, Any] | str | Path


def normalize_report_input(report: ReportInput) -> dict[str, Any]:
    """Normalize a result object, JSON path, or mapping into a report dictionary."""
    if isinstance(report, CampaignExecutionResult):
        return report.to_report_dict()
    if isinstance(report, (str, Path)):
        fp = Path(report)
        if not fp.is_file():
            raise KsharValidationError(f"Report JSON file not found: {fp}")
        try:
            loaded = json.loads(fp.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            raise KsharValidationError(f"Invalid report JSON in '{fp}': {exc}") from exc
        if not isinstance(loaded, dict):
            raise KsharValidationError(f"Report JSON root in '{fp}' must be an object")
        return dict(loaded)
    if isinstance(report, Mapping):
        return dict(report)
    raise KsharValidationError(f"Unsupported report input type: {type(report).__name__}")


@dataclass(frozen=True, slots=True)
class RegressionThresholds:
    """Configurable regression policy bounds for automated CI gating."""

    max_latency_p99_regression_ratio: float = 0.20
    max_throughput_drop_ratio: float = 0.15
    max_bandwidth_drop_ratio: float = 0.15
    max_sensitivity_score_increase_ratio: float = 0.25
    max_relative_l2_delta: float = 0.05
    max_kl_delta: float = 0.10
    max_non_finite_rate_delta: float = 0.0

    def __post_init__(self) -> None:
        fields = (
            self.max_latency_p99_regression_ratio,
            self.max_throughput_drop_ratio,
            self.max_bandwidth_drop_ratio,
            self.max_sensitivity_score_increase_ratio,
            self.max_relative_l2_delta,
            self.max_kl_delta,
            self.max_non_finite_rate_delta,
        )
        if any(v < 0.0 or not math.isfinite(v) for v in fields):
            raise KsharValidationError("RegressionThresholds values must be finite and >= 0.0")


@dataclass(frozen=True, slots=True)
class MetricRegressionDelta:
    """Comparison record for one aligned metric between baseline and candidate reports."""

    category: str
    target: str
    metric: str
    baseline_value: float
    candidate_value: float
    abs_delta: float
    rel_delta: float
    regressed: bool
    improved: bool
    note: str = ""


@dataclass(frozen=True, slots=True)
class ReportDiffResult:
    """Structured regression summary comparing two Kshar experiment reports."""

    baseline_run_id: str
    candidate_run_id: str
    passed: bool
    deltas: tuple[MetricRegressionDelta, ...]
    regressions: tuple[MetricRegressionDelta, ...]
    improvements: tuple[MetricRegressionDelta, ...]


def _make_delta(
    *,
    category: str,
    target: str,
    metric: str,
    base: float,
    cand: float,
    higher_is_better: bool,
    max_rel_regression: float | None = None,
    max_abs_increase: float | None = None,
    eps: float = 1e-12,
) -> MetricRegressionDelta:
    abs_delta = cand - base
    denom = max(abs(base), eps)
    rel_delta = abs_delta / denom

    regressed = False
    improved = False
    note = "within threshold"

    if not math.isfinite(cand) and math.isfinite(base):
        regressed = True
        note = "became non-finite"
    elif higher_is_better:
        drop_ratio = (base - cand) / denom
        if max_rel_regression is not None and drop_ratio > max_rel_regression:
            regressed = True
            note = f"dropped {drop_ratio:.2%} > {max_rel_regression:.2%}"
        elif rel_delta > 0.05:
            improved = True
            note = f"improved +{rel_delta:.2%}"
    else:
        inc_ratio = (cand - base) / denom
        if max_rel_regression is not None and inc_ratio > max_rel_regression:
            regressed = True
            note = f"increased {inc_ratio:.2%} > {max_rel_regression:.2%}"
        elif max_abs_increase is not None and abs_delta > max_abs_increase:
            regressed = True
            note = f"delta +{abs_delta:.4g} > +{max_abs_increase:.4g}"
        elif rel_delta < -0.05:
            improved = True
            note = f"improved {rel_delta:.2%}"

    return MetricRegressionDelta(
        category=category,
        target=target,
        metric=metric,
        baseline_value=base,
        candidate_value=cand,
        abs_delta=abs_delta,
        rel_delta=rel_delta,
        regressed=regressed,
        improved=improved,
        note=note,
    )


def diff_reports(
    baseline: ReportInput,
    candidate: ReportInput,
    *,
    thresholds: RegressionThresholds | None = None,
) -> ReportDiffResult:
    """Compare two reports across HDR latency, stress kernels, and ML sensitivity."""
    th = thresholds if thresholds is not None else RegressionThresholds()
    base_doc = normalize_report_input(baseline)
    cand_doc = normalize_report_input(candidate)

    deltas: list[MetricRegressionDelta] = []

    b_hdr = base_doc.get("hdr_summary")
    c_hdr = cand_doc.get("hdr_summary")
    if isinstance(b_hdr, Mapping) and isinstance(c_hdr, Mapping):
        for metric_key, limit in (
            ("p50", th.max_latency_p99_regression_ratio),
            ("p95", th.max_latency_p99_regression_ratio),
            ("p99", th.max_latency_p99_regression_ratio),
        ):
            if metric_key in b_hdr and metric_key in c_hdr:
                deltas.append(
                    _make_delta(
                        category="latency",
                        target="hdr_summary",
                        metric=metric_key,
                        base=float(b_hdr[metric_key]),
                        cand=float(c_hdr[metric_key]),
                        higher_is_better=False,
                        max_rel_regression=limit,
                    )
                )

    b_stress = {
        str(item["kind"]): item
        for item in base_doc.get("stress_results", [])
        if isinstance(item, Mapping) and "kind" in item
    }
    c_stress = {
        str(item["kind"]): item
        for item in cand_doc.get("stress_results", [])
        if isinstance(item, Mapping) and "kind" in item
    }
    for kind in sorted(set(b_stress.keys()) & set(c_stress.keys())):
        b_item = b_stress[kind]
        c_item = c_stress[kind]
        deltas.append(
            _make_delta(
                category="stress",
                target=kind,
                metric="ops_per_sec",
                base=float(b_item.get("ops_per_sec", 0.0)),
                cand=float(c_item.get("ops_per_sec", 0.0)),
                higher_is_better=True,
                max_rel_regression=th.max_throughput_drop_ratio,
            )
        )
        b_bw = float(b_item.get("gib_per_sec", 0.0))
        c_bw = float(c_item.get("gib_per_sec", 0.0))
        if b_bw > 0.0 or c_bw > 0.0:
            deltas.append(
                _make_delta(
                    category="stress",
                    target=kind,
                    metric="gib_per_sec",
                    base=b_bw,
                    cand=c_bw,
                    higher_is_better=True,
                    max_rel_regression=th.max_bandwidth_drop_ratio,
                )
            )

    b_ml = base_doc.get("ml_sensitivity")
    c_ml = cand_doc.get("ml_sensitivity")
    if isinstance(b_ml, Mapping) and isinstance(c_ml, Mapping):
        b_layers = {
            str(layer["target_name"]): layer
            for layer in b_ml.get("layers", [])
            if isinstance(layer, Mapping) and "target_name" in layer
        }
        c_layers = {
            str(layer["target_name"]): layer
            for layer in c_ml.get("layers", [])
            if isinstance(layer, Mapping) and "target_name" in layer
        }
        for target_name in sorted(set(b_layers.keys()) & set(c_layers.keys())):
            bl = b_layers[target_name]
            cl = c_layers[target_name]
            deltas.append(
                _make_delta(
                    category="ml",
                    target=target_name,
                    metric="sensitivity_score",
                    base=float(bl.get("sensitivity_score", 0.0)),
                    cand=float(cl.get("sensitivity_score", 0.0)),
                    higher_is_better=False,
                    max_rel_regression=th.max_sensitivity_score_increase_ratio,
                )
            )
            deltas.append(
                _make_delta(
                    category="ml",
                    target=target_name,
                    metric="non_finite_trial_rate",
                    base=float(bl.get("non_finite_trial_rate", 0.0)),
                    cand=float(cl.get("non_finite_trial_rate", 0.0)),
                    higher_is_better=False,
                    max_abs_increase=th.max_non_finite_rate_delta,
                )
            )
            b_rel = bl.get("mean_relative_l2")
            c_rel = cl.get("mean_relative_l2")
            if b_rel is not None and c_rel is not None:
                deltas.append(
                    _make_delta(
                        category="ml",
                        target=target_name,
                        metric="mean_relative_l2",
                        base=float(b_rel),
                        cand=float(c_rel),
                        higher_is_better=False,
                        max_abs_increase=th.max_relative_l2_delta,
                    )
                )
            b_kl = bl.get("mean_kl_divergence")
            c_kl = cl.get("mean_kl_divergence")
            if b_kl is not None and c_kl is not None:
                deltas.append(
                    _make_delta(
                        category="ml",
                        target=target_name,
                        metric="mean_kl_divergence",
                        base=float(b_kl),
                        cand=float(c_kl),
                        higher_is_better=False,
                        max_abs_increase=th.max_kl_delta,
                    )
                )

    regressions = tuple(d for d in deltas if d.regressed)
    improvements = tuple(d for d in deltas if d.improved)
    return ReportDiffResult(
        baseline_run_id=str(base_doc.get("run_id", "baseline")),
        candidate_run_id=str(cand_doc.get("run_id", "candidate")),
        passed=(len(regressions) == 0),
        deltas=tuple(deltas),
        regressions=regressions,
        improvements=improvements,
    )


def format_diff_markdown(diff: ReportDiffResult) -> str:
    """Format a ``ReportDiffResult`` into a Markdown regression comparison table."""
    status_label = "PASS" if diff.passed else f"FAIL ({len(diff.regressions)} regression(s))"
    lines = [
        f"## Kshar Regression Diff (`{diff.baseline_run_id}` -> `{diff.candidate_run_id}`)",
        "",
        f"- **Gate Verdict:** {status_label}",
        f"- **Metrics Compared:** {len(diff.deltas)}",
        f"- **Regressions:** {len(diff.regressions)}",
        f"- **Improvements:** {len(diff.improvements)}",
        "",
        "| Category | Target | Metric | Baseline | Candidate | Delta | Rel Delta | Status | Note |",
        "| --- | --- | --- | ---: | ---: | ---: | ---: | --- | --- |",
    ]
    for d in diff.deltas:
        flag = "REGRESSED" if d.regressed else ("IMPROVED" if d.improved else "OK")
        lines.append(
            f"| {d.category} | `{d.target}` | `{d.metric}` | "
            f"{d.baseline_value:.6g} | {d.candidate_value:.6g} | "
            f"{d.abs_delta:+.4g} | {d.rel_delta:+.2%} | {flag} | {d.note} |"
        )
    return "\n".join(lines) + "\n"
