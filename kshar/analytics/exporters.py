# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Structured JSON, CSV, Markdown, and Prometheus exporters for Kshar telemetry."""

from __future__ import annotations

import csv
import json
import re
from collections.abc import Mapping
from pathlib import Path
from typing import Any

from kshar.analytics.diff import (
    ReportDiffResult,
    ReportInput,
    format_diff_markdown,
    normalize_report_input,
)
from kshar.campaigns.loader import validate_report_payload
from kshar.exceptions import KsharValidationError

_PROM_LABEL_ESCAPE = re.compile(r'(["\\\n])')


def _escape_prom_label(value: str) -> str:
    return _PROM_LABEL_ESCAPE.sub(
        lambda m: "\\" + ("n" if m.group(1) == "\n" else m.group(1)),
        value,
    )


def export_json(
    report: ReportInput,
    out_path: str | Path,
    *,
    validate: bool = True,
) -> Path:
    """Export a Kshar execution report to formatted JSON on disk."""
    doc = normalize_report_input(report)
    if validate:
        validate_report_payload(doc)
    dest = Path(out_path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(json.dumps(doc, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return dest


def export_csv_summary(report: ReportInput, out_path: str | Path) -> Path:
    """Flatten HDR, stress, fault, and ML sensitivity metrics into tabular CSV rows."""
    doc = normalize_report_input(report)
    run_id = str(doc.get("run_id", ""))
    campaign_id = str(doc.get("campaign_id", ""))

    rows: list[dict[str, Any]] = []

    hdr = doc.get("hdr_summary")
    if isinstance(hdr, Mapping):
        for metric_name in ("min_value", "mean", "p50", "p95", "p99", "p99_9", "max_value"):
            if metric_name in hdr and hdr[metric_name] is not None:
                rows.append(
                    {
                        "run_id": run_id,
                        "campaign_id": campaign_id,
                        "category": "hdr_latency",
                        "target": "hdr_summary",
                        "metric": f"{metric_name}_ns",
                        "value": float(hdr[metric_name]),
                    }
                )

    for stress in doc.get("stress_results", []):
        if not isinstance(stress, Mapping):
            continue
        kind = str(stress.get("kind", "stress"))
        for metric_name in ("total_ops", "elapsed_ns", "ops_per_sec", "gib_per_sec"):
            if metric_name in stress and stress[metric_name] is not None:
                rows.append(
                    {
                        "run_id": run_id,
                        "campaign_id": campaign_id,
                        "category": "stress",
                        "target": kind,
                        "metric": metric_name,
                        "value": float(stress[metric_name]),
                    }
                )

    for idx, fault in enumerate(doc.get("fault_reports", [])):
        if not isinstance(fault, Mapping):
            continue
        target = f"{fault.get('target_name', 'fault')}[{idx}]"
        for metric_name in (
            "elements_mutated",
            "bits_flipped",
            "nan_inf_induced",
            "subnormals_induced",
            "elapsed_ns",
        ):
            if metric_name in fault and fault[metric_name] is not None:
                rows.append(
                    {
                        "run_id": run_id,
                        "campaign_id": campaign_id,
                        "category": "fault",
                        "target": target,
                        "metric": metric_name,
                        "value": float(fault[metric_name]),
                    }
                )

    ml = doc.get("ml_sensitivity")
    if isinstance(ml, Mapping):
        for layer in ml.get("layers", []):
            if not isinstance(layer, Mapping):
                continue
            target = str(layer.get("target_name", "layer"))
            for metric_name in (
                "sensitivity_score",
                "mean_relative_l2",
                "mean_kl_divergence",
                "mean_topk_flip_rate",
                "non_finite_trial_rate",
                "rank",
            ):
                val = layer.get(metric_name)
                if val is not None:
                    rows.append(
                        {
                            "run_id": run_id,
                            "campaign_id": campaign_id,
                            "category": "ml_sensitivity",
                            "target": target,
                            "metric": metric_name,
                            "value": float(val),
                        }
                    )

    dest = Path(out_path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    fieldnames = ["run_id", "campaign_id", "category", "target", "metric", "value"]
    with dest.open("w", encoding="utf-8", newline="") as fh:
        writer = csv.DictWriter(fh, fieldnames=fieldnames, lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    return dest


def export_markdown_summary(
    report: ReportInput,
    out_path: str | Path | None = None,
    *,
    diff: ReportDiffResult | None = None,
) -> str:
    """Render an engineering Markdown report and optionally write it to ``out_path``."""
    doc = normalize_report_input(report)
    env = doc.get("environment", {})
    env_map = env if isinstance(env, Mapping) else {}

    lines = [
        f"# Kshar Report: `{doc.get('campaign_id', 'unknown')}`",
        "",
        f"- **Run ID:** `{doc.get('run_id', '')}`",
        f"- **Status:** `{doc.get('status', 'unknown')}`",
        f"- **Seed:** `{doc.get('seed', 0)}`",
        f"- **Duration (ms):** {float(doc.get('duration_ms', 0.0)):.3f}",
        (
            f"- **Environment:** `{env_map.get('os', '?')}/{env_map.get('arch', '?')}` "
            f"(cores={env_map.get('logical_cores', '?')}, "
            f"avx2={env_map.get('has_avx2', False)}, neon={env_map.get('has_neon', False)})"
        ),
        "",
    ]

    stress_list = doc.get("stress_results", [])
    if isinstance(stress_list, list) and stress_list:
        lines.extend(
            [
                "## Hardware Stress Benchmarks",
                "",
                "| Kernel | Threads | Total Ops | Ops/sec | Bandwidth (GiB/s) |",
                "| --- | ---: | ---: | ---: | ---: |",
            ]
        )
        for item in stress_list:
            if not isinstance(item, Mapping):
                continue
            lines.append(
                f"| `{item.get('kind', '')}` | {int(item.get('threads_used', 0))} | "
                f"{int(item.get('total_ops', 0))} | {float(item.get('ops_per_sec', 0.0)):.2f} | "
                f"{float(item.get('gib_per_sec', 0.0)):.4f} |"
            )
        lines.append("")

    ml = doc.get("ml_sensitivity")
    if isinstance(ml, Mapping) and ml.get("layers"):
        lines.extend(
            [
                "## ML Sensitivity Ranking",
                "",
                "| Rank | Target | DType | Numel | Non-Finite Rate | Sensitivity Score |",
                "| ---: | --- | --- | ---: | ---: | ---: |",
            ]
        )
        for layer in ml["layers"]:
            if not isinstance(layer, Mapping):
                continue
            lines.append(
                f"| {int(layer.get('rank', 0))} | `{layer.get('target_name', '')}` | "
                f"`{layer.get('dtype', '')}` | {int(layer.get('numel', 0))} | "
                f"{float(layer.get('non_finite_trial_rate', 0.0)):.2%} | "
                f"{float(layer.get('sensitivity_score', 0.0)):.6g} |"
            )
        lines.append("")

    if diff is not None:
        lines.append(format_diff_markdown(diff).rstrip())
        lines.append("")

    rendered = "\n".join(lines).rstrip() + "\n"
    if out_path is not None:
        dest = Path(out_path)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(rendered, encoding="utf-8")
    return rendered


def export_prometheus_metrics(report: ReportInput, *, prefix: str = "kshar") -> str:
    """Serialize report telemetry into Prometheus text exposition format."""
    clean_prefix = prefix.strip()
    if not clean_prefix or not re.match(r"^[a-zA-Z_:][a-zA-Z0-9_:]*$", clean_prefix):
        raise KsharValidationError(f"Invalid Prometheus metric prefix '{prefix}'")

    doc = normalize_report_input(report)
    camp_id = _escape_prom_label(str(doc.get("campaign_id", "unknown")))
    run_id = _escape_prom_label(str(doc.get("run_id", "")))
    lines: list[str] = []

    hdr = doc.get("hdr_summary")
    if isinstance(hdr, Mapping):
        lines.append(f"# HELP {clean_prefix}_latency_ns Recorded latency summary quantiles (ns).")
        lines.append(f"# TYPE {clean_prefix}_latency_ns gauge")
        for q in ("p50", "p95", "p99"):
            if q in hdr and hdr[q] is not None:
                lines.append(
                    f'{clean_prefix}_latency_ns{{campaign="{camp_id}",run="{run_id}",'
                    f'quantile="{q}"}} {float(hdr[q]):.6f}'
                )

    stress_list = doc.get("stress_results", [])
    if isinstance(stress_list, list) and stress_list:
        lines.append(f"# HELP {clean_prefix}_stress_ops_per_sec Measured kernel throughput.")
        lines.append(f"# TYPE {clean_prefix}_stress_ops_per_sec gauge")
        for item in stress_list:
            if not isinstance(item, Mapping):
                continue
            kind = _escape_prom_label(str(item.get("kind", "stress")))
            val = float(item.get("ops_per_sec", 0.0))
            lines.append(
                f'{clean_prefix}_stress_ops_per_sec{{campaign="{camp_id}",run="{run_id}",'
                f'kind="{kind}"}} {val:.6f}'
            )

    ml = doc.get("ml_sensitivity")
    if isinstance(ml, Mapping) and ml.get("layers"):
        lines.append(
            f"# HELP {clean_prefix}_ml_layer_sensitivity_score Composite ML layer fragility."
        )
        lines.append(f"# TYPE {clean_prefix}_ml_layer_sensitivity_score gauge")
        for layer in ml["layers"]:
            if not isinstance(layer, Mapping):
                continue
            target = _escape_prom_label(str(layer.get("target_name", "layer")))
            score = float(layer.get("sensitivity_score", 0.0))
            lines.append(
                f'{clean_prefix}_ml_layer_sensitivity_score{{campaign="{camp_id}",'
                f'run="{run_id}",target="{target}"}} {score:.6f}'
            )

    return "\n".join(lines) + ("\n" if lines else "")
