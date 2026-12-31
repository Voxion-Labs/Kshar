#!/usr/bin/env python3
# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Collect baseline/PR benchmarks and render numerical drift regression comments."""

from __future__ import annotations

import argparse
import json
import math
import os
import time
import urllib.error
import urllib.request
from collections.abc import Mapping
from pathlib import Path
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import __version__, core_build_version
from kshar.analytics import RegressionThresholds, ReportDiffResult, diff_reports
from kshar.api import KsharClient, StressRequest
from kshar.frontend import write_static_report
from kshar.ml import LayerSensitivityScanner, NumpyModelAdapter, SensitivityScanConfig

COMMENT_MARKER = "<!-- voxion-bot-pr-benchmark -->"


def _bench_mlp_forward(params: dict[str, NDArray[Any]], x: NDArray[Any]) -> NDArray[Any]:
    hidden = np.maximum(0.0, x @ params["w1"] + params["b1"])
    logits: NDArray[Any] = hidden @ params["w2"] + params["b2"]
    return logits


def _measure_injector_overhead(
    client: KsharClient,
    *,
    elements: int,
    iterations: int,
    seed: int,
) -> dict[str, float | int | str]:
    buf = np.linspace(1.0, 16.0, elements, dtype=np.float32)
    client.inject_array(buf, region="exponent", injection_rate=0.001, seed=seed)

    total_cpp_ns = 0
    t0 = time.perf_counter_ns()
    for step in range(iterations):
        outcome, _ = client.inject_array(
            buf,
            region="exponent",
            injection_rate=0.001,
            seed=seed + step + 1,
            target_name="pr_bench_tensor",
        )
        total_cpp_ns += outcome.elapsed_ns
    total_wall_ns = max(1, time.perf_counter_ns() - t0)
    mean_wall_ns = float(total_wall_ns) / float(iterations)
    mean_cpp_ns = float(total_cpp_ns) / float(iterations)
    total_bytes = float(elements) * float(buf.itemsize) * float(iterations)
    gib_per_sec = total_bytes / ((float(total_wall_ns) / 1e9) * float(1 << 30))
    return {
        "core_version": core_build_version(),
        "elements": elements,
        "iterations": iterations,
        "mean_wall_ns": mean_wall_ns,
        "mean_cpp_ns": mean_cpp_ns,
        "dispatch_overhead_ns": max(0.0, mean_wall_ns - mean_cpp_ns),
        "throughput_gib_per_sec": gib_per_sec,
    }


def collect_benchmark_snapshot(
    *,
    run_id: str,
    seed: int = 2026,
    threads: int = 2,
    max_iterations: int = 2048,
    trials: int = 3,
    elements: int = 65_536,
    inj_iterations: int = 40,
) -> dict[str, Any]:
    """Run deterministic stress, injector overhead, and ML numerical drift measurements."""
    with KsharClient() as client:
        info = client.system_info()
        stress_specs = (
            StressRequest(
                kind="simd_throughput",
                threads=threads,
                duration_ms=25,
                max_iterations=max_iterations,
                seed=seed,
                params={"vector_elements": 2048},
            ),
            StressRequest(
                kind="memory_bandwidth",
                threads=threads,
                duration_ms=25,
                max_iterations=max(16, max_iterations // 64),
                seed=seed + 1,
                params={"working_set_bytes": 131_072},
            ),
            StressRequest(
                kind="false_sharing",
                threads=threads,
                duration_ms=25,
                max_iterations=max_iterations,
                seed=seed + 2,
            ),
        )
        stress_rows: list[dict[str, Any]] = []
        for req in stress_specs:
            resp = client.run_stress(req)
            stress_rows.append(
                {
                    "kind": resp.kind,
                    "threads_used": resp.threads_used,
                    "total_ops": resp.total_ops,
                    "elapsed_ns": resp.elapsed_ns,
                    "ops_per_sec": resp.ops_per_sec,
                    "gib_per_sec": resp.gib_per_sec,
                }
            )

        injector_bench = _measure_injector_overhead(
            client,
            elements=elements,
            iterations=inj_iterations,
            seed=seed,
        )

    rng = np.random.default_rng(seed)
    params = {
        "w1": rng.standard_normal((8, 16), dtype=np.float32) * 0.2,
        "b1": np.zeros(16, dtype=np.float32),
        "w2": rng.standard_normal((16, 4), dtype=np.float32) * 0.2,
        "b2": np.zeros(4, dtype=np.float32),
    }
    inputs = rng.standard_normal((6, 8), dtype=np.float32)
    adapter = NumpyModelAdapter(params, _bench_mlp_forward)
    scanner = LayerSensitivityScanner(
        SensitivityScanConfig(
            trials_per_target=trials,
            region="exponent",
            target_count=1,
            base_seed=seed,
        )
    )
    ml_report = scanner.scan(adapter, inputs)

    return {
        "schema_version": 1,
        "campaign_id": "kshar.ci.pr_benchmark",
        "run_id": run_id,
        "status": "completed",
        "seed": seed,
        "kshar_version": __version__,
        "environment": {
            "os": info.os,
            "arch": info.arch,
            "physical_cores": info.physical_cores,
            "logical_cores": info.logical_cores,
            "cache_line_bytes": info.cache_line_bytes,
            "has_avx2": info.has_avx2,
            "has_neon": info.has_neon,
        },
        "injector_bench": injector_bench,
        "stress_results": stress_rows,
        "ml_sensitivity": {
            "most_sensitive_target": ml_report.most_sensitive_target,
            "total_trials": ml_report.total_trials,
            "total_nan_inf_trials": ml_report.total_nan_inf_trials,
            "layers": [
                {
                    "target_name": layer.target_name,
                    "sensitivity_score": layer.sensitivity_score,
                    "mean_relative_l2": layer.mean_relative_l2,
                    "min_cosine_similarity": layer.min_cosine_similarity,
                    "mean_kl_divergence": layer.mean_kl_divergence,
                    "non_finite_trial_rate": layer.non_finite_trial_rate,
                }
                for layer in ml_report.layers
            ],
        },
    }


def _pct_delta(base: float, head: float) -> str:
    if not math.isfinite(base) or not math.isfinite(head):
        return "n/a"
    if abs(base) <= 1e-12:
        return "0.00%" if abs(head) <= 1e-12 else "n/a"
    return f"{((head - base) / abs(base)) * 100.0:+.2f}%"


def build_pr_comment_markdown(
    base_doc: Mapping[str, Any],
    head_doc: Mapping[str, Any],
    *,
    base_sha: str,
    head_sha: str,
    thresholds: RegressionThresholds | None = None,
) -> tuple[str, ReportDiffResult]:
    """Generate an idempotent Markdown PR comment comparing baseline and candidate runs."""
    diff_res = diff_reports(base_doc, head_doc, thresholds=thresholds)
    drift_ok = not any(d.category == "ml" and d.regressed for d in diff_res.deltas)
    verdict = "PASS" if diff_res.passed else ("PERF_VARIANCE_ONLY" if drift_ok else "DRIFT_FLAGGED")

    lines = [
        COMMENT_MARKER,
        "### voxion-bot PR Benchmark & Numerical Drift Report",
        "",
        f"- **Comparison:** `{base_sha[:7]}` -> `{head_sha[:7]}`",
        f"- **Regression Gate Verdict:** `{verdict}` "
        f"(compared={len(diff_res.deltas)}, flagged={len(diff_res.regressions)}, "
        f"improved={len(diff_res.improvements)})",
        "",
    ]

    b_inj = base_doc.get("injector_bench")
    h_inj = head_doc.get("injector_bench")
    if isinstance(b_inj, Mapping) and isinstance(h_inj, Mapping):
        lines.extend(
            [
                "#### Zero-Copy Injector & Dispatch Latency",
                "| Metric | Baseline | Candidate | Delta |",
                "| :--- | ---: | ---: | ---: |",
            ]
        )
        metrics = (
            ("Mean Wall (us)", "mean_wall_ns", 0.001),
            ("Mean C++ Kernel (us)", "mean_cpp_ns", 0.001),
            ("Dispatch Overhead (us)", "dispatch_overhead_ns", 0.001),
            ("Bandwidth Eq (GiB/s)", "throughput_gib_per_sec", 1.0),
        )
        for label, key, scale in metrics:
            b_val = float(b_inj.get(key, 0.0)) * scale
            h_val = float(h_inj.get(key, 0.0)) * scale
            lines.append(f"| {label} | {b_val:.2f} | {h_val:.2f} | {_pct_delta(b_val, h_val)} |")
        lines.append("")

    if diff_res.deltas:
        lines.extend(
            [
                "#### Kernel Throughput & ML Numerical Drift Deltas",
                "| Status | Scope | Metric | Baseline | Candidate | Delta |",
                "| :--- | :--- | :--- | ---: | ---: | ---: |",
            ]
        )
        for d in diff_res.deltas:
            flag = "FLAGGED" if d.regressed else ("IMPROVED" if d.improved else "OK")
            lines.append(
                f"| {flag} | `{d.category}:{d.target}` | `{d.metric}` | "
                f"{d.baseline_value:.4g} | {d.candidate_value:.4g} | {d.rel_delta * 100.0:+.2f}% |"
            )
        lines.append("")

    return "\n".join(lines), diff_res


def _github_request(
    url: str,
    *,
    token: str,
    method: str = "GET",
    payload: dict[str, Any] | None = None,
) -> Any:
    body = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {
        "Accept": "application/vnd.github+json",
        "Authorization": f"Bearer {token}",
        "User-Agent": "voxion-bot-pr-benchmark",
        "X-GitHub-Api-Version": "2022-11-28",
    }
    if body is not None:
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=body, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=20) as resp:
        return json.loads(resp.read().decode("utf-8"))


def upsert_pr_comment(*, repo: str, pr_number: int, body: str, token: str) -> str:
    """Create or update the sticky ``voxion-bot`` PR benchmark comment."""
    list_url = f"https://api.github.com/repos/{repo}/issues/{pr_number}/comments?per_page=100"
    comments = _github_request(list_url, token=token, method="GET")
    existing_id: int | None = None
    if isinstance(comments, list):
        for item in comments:
            if isinstance(item, Mapping) and COMMENT_MARKER in str(item.get("body", "")):
                existing_id = int(item["id"])
                break

    if existing_id is not None:
        patch_url = f"https://api.github.com/repos/{repo}/issues/comments/{existing_id}"
        _github_request(patch_url, token=token, method="PATCH", payload={"body": body})
        return f"updated comment {existing_id}"

    post_url = f"https://api.github.com/repos/{repo}/issues/{pr_number}/comments"
    created = _github_request(post_url, token=token, method="POST", payload={"body": body})
    return f"created comment {created.get('id', 'unknown')}"


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Kshar PR benchmark and numerical drift runner.")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_col = sub.add_parser("collect", help="Run benchmarks and write report JSON.")
    p_col.add_argument("--run-id", default="pr-bench", help="Run identifier.")
    p_col.add_argument("--seed", type=int, default=2026, help="Deterministic seed.")
    p_col.add_argument("--threads", type=int, default=2, help="Stress thread count.")
    p_col.add_argument("--out-json", required=True, help="Output JSON report path.")

    p_cmp = sub.add_parser("compare", help="Compare baseline and candidate JSON reports.")
    p_cmp.add_argument("--base-json", required=True, help="Baseline benchmark JSON path.")
    p_cmp.add_argument("--head-json", required=True, help="Candidate benchmark JSON path.")
    p_cmp.add_argument("--base-sha", default="baseline", help="Baseline commit SHA.")
    p_cmp.add_argument("--head-sha", default="candidate", help="Candidate commit SHA.")
    p_cmp.add_argument("--out-md", help="Write Markdown summary report path.")
    p_cmp.add_argument("--out-html", help="Write static Zero-JS HTML/SVG diff report path.")
    p_cmp.add_argument("--repo", help="GitHub repository slug (owner/name).")
    p_cmp.add_argument("--pr-number", type=int, help="Pull request number to comment on.")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    """CLI entrypoint for collecting and comparing PR benchmarks."""
    args = _parse_args(argv)
    if args.cmd == "collect":
        doc = collect_benchmark_snapshot(
            run_id=str(args.run_id),
            seed=int(args.seed),
            threads=int(args.threads),
        )
        dest = Path(args.out_json)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(json.dumps(doc, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        return 0

    base_doc = json.loads(Path(args.base_json).read_text(encoding="utf-8"))
    head_doc = json.loads(Path(args.head_json).read_text(encoding="utf-8"))
    md_text, _ = build_pr_comment_markdown(
        base_doc,
        head_doc,
        base_sha=str(args.base_sha),
        head_sha=str(args.head_sha),
    )

    if args.out_md:
        md_path = Path(args.out_md)
        md_path.parent.mkdir(parents=True, exist_ok=True)
        md_path.write_text(md_text + "\n", encoding="utf-8")

    if args.out_html:
        write_static_report(head_doc, Path(args.out_html), diff_against=base_doc)

    if args.repo and args.pr_number:
        token = os.environ.get("GITHUB_TOKEN", "").strip()
        if token:
            try:
                status = upsert_pr_comment(
                    repo=str(args.repo),
                    pr_number=int(args.pr_number),
                    body=md_text,
                    token=token,
                )
                print(f"voxion-bot PR comment: {status}")
            except urllib.error.HTTPError as exc:
                print(f"Skipping PR comment update (HTTP {exc.code})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
