# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommand for cross-run regression diffing and CI policy gating (`kshar diff`)."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

from kshar.analytics import RegressionThresholds, diff_reports, format_diff_markdown


def _handle_diff(args: argparse.Namespace) -> int:
    thresholds = RegressionThresholds(
        max_latency_p99_regression_ratio=float(args.max_p99_ratio),
        max_throughput_drop_ratio=float(args.max_throughput_drop),
        max_bandwidth_drop_ratio=float(args.max_bandwidth_drop),
        max_sensitivity_score_increase_ratio=float(args.max_sensitivity_ratio),
        max_relative_l2_delta=float(args.max_l2_delta),
        max_kl_delta=float(args.max_kl_delta),
        max_non_finite_rate_delta=float(args.max_nf_delta),
    )
    result = diff_reports(Path(args.baseline), Path(args.candidate), thresholds=thresholds)

    fmt = "json" if bool(args.json) else str(args.format).lower()
    if fmt == "json":
        payload: dict[str, Any] = {
            "baseline_run_id": result.baseline_run_id,
            "candidate_run_id": result.candidate_run_id,
            "passed": result.passed,
            "regressions_count": len(result.regressions),
            "improvements_count": len(result.improvements),
            "deltas": [
                {
                    "category": d.category,
                    "target": d.target,
                    "metric": d.metric,
                    "baseline_value": d.baseline_value,
                    "candidate_value": d.candidate_value,
                    "abs_delta": d.abs_delta,
                    "rel_delta": d.rel_delta,
                    "regressed": d.regressed,
                    "improved": d.improved,
                    "note": d.note,
                }
                for d in result.deltas
            ],
        }
        output_text = json.dumps(payload, indent=2, sort_keys=True) + "\n"
    elif fmt == "markdown":
        output_text = format_diff_markdown(result)
    else:
        verdict = "PASS" if result.passed else "FAIL"
        lines = [
            (
                f"Kshar Regression Diff [{verdict}]: "
                f"{result.baseline_run_id} -> {result.candidate_run_id}"
            ),
            f"  compared={len(result.deltas)}, regressions={len(result.regressions)}, "
            f"improvements={len(result.improvements)}",
        ]
        for d in result.deltas:
            tag = "REGRESSED" if d.regressed else ("IMPROVED" if d.improved else "OK")
            lines.append(
                f"  [{tag:<9}] {d.category}:{d.target}.{d.metric} "
                f"{d.baseline_value:.6g} -> {d.candidate_value:.6g} ({d.rel_delta:+.2%}) {d.note}"
            )
        output_text = "\n".join(lines) + "\n"

    if args.out is not None:
        dest = Path(args.out)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(output_text, encoding="utf-8")
    else:
        print(output_text, end="")

    return 0 if result.passed else 1


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register the ``kshar diff`` regression gating subcommand."""
    p_diff = subparsers.add_parser(
        "diff",
        help="Compare baseline vs candidate Kshar report JSON files for regressions.",
    )
    p_diff.add_argument("baseline", help="Path to baseline report JSON file.")
    p_diff.add_argument("candidate", help="Path to candidate report JSON file.")
    p_diff.add_argument("--max-p99-ratio", type=float, default=0.20, help="Max p99 latency ratio.")
    p_diff.add_argument("--max-throughput-drop", type=float, default=0.15, help="Max ops/s drop.")
    p_diff.add_argument("--max-bandwidth-drop", type=float, default=0.15, help="Max GiB/s drop.")
    p_diff.add_argument(
        "--max-sensitivity-ratio", type=float, default=0.25, help="Max ML score rise."
    )
    p_diff.add_argument("--max-l2-delta", type=float, default=0.05, help="Max rel L2 delta.")
    p_diff.add_argument("--max-kl-delta", type=float, default=0.10, help="Max KL divergence delta.")
    p_diff.add_argument("--max-nf-delta", type=float, default=0.0, help="Max NaN/Inf rate delta.")
    p_diff.add_argument(
        "--format",
        default="text",
        choices=("text", "markdown", "json"),
        help="Output formatting style.",
    )
    p_diff.add_argument("--out", help="Write formatted diff output to file.")
    p_diff.add_argument("--json", action="store_true", help="Alias for --format json.")
    return {"diff": _handle_diff}
