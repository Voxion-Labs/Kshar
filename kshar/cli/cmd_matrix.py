# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommand for campaign profiles and matrix parameter sweeps (`kshar matrix`)."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

import numpy as np

from kshar.api import KsharClient
from kshar.campaigns import CampaignExecutionResult, export_replay_bundle
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError
from kshar.ml import NumpyModelAdapter


def _build_demo_ml_pair(seed: int) -> tuple[NumpyModelAdapter, Any]:
    rng = np.random.default_rng(seed)
    params: dict[str, Any] = {
        "w1": rng.normal(0.0, 0.8, size=(6, 12)).astype(np.float32),
        "b1": np.full(12, 1.5, dtype=np.float32),
        "w2": rng.normal(0.0, 0.4, size=(12, 4)).astype(np.float32),
        "b2": np.zeros(4, dtype=np.float32),
    }

    def _fwd(p: Any, x_in: Any) -> Any:
        h = np.maximum(0.0, x_in @ p["w1"] + p["b1"])
        return h @ p["w2"] + p["b2"]

    x = rng.normal(0.0, 1.0, size=(8, 6)).astype(np.float32)
    return NumpyModelAdapter(params, _fwd, default_seed=seed), x


def _handle_matrix(args: argparse.Namespace) -> int:
    seed = int(args.seed, 0)
    regions = [r.strip() for r in str(args.regions).split(",") if r.strip()]
    counts = [int(c.strip()) for c in str(args.counts).split(",") if c.strip()]
    if not regions or not counts:
        raise KsharValidationError("--regions and --counts must be non-empty comma lists")

    with KsharClient() as client:
        res: CampaignExecutionResult
        if args.campaign is not None:
            res = client.run_campaign(Path(args.campaign))
        elif args.profile is not None:
            prof_name = str(args.profile)
            if "ml" in prof_name:
                adapter, inputs = _build_demo_ml_pair(seed)
                res = client.run_profile(
                    prof_name, model_adapter=adapter, model_inputs=inputs, seed_override=seed
                )
            else:
                res = client.run_profile(prof_name, seed_override=seed)
        else:
            spec: dict[str, Any] = {
                "schema_version": 1,
                "campaign": {
                    "id": "kshar.cli.matrix_sweep",
                    "name": "CLI Cartesian Matrix Sweep",
                    "mode": "matrix",
                },
                "reproducibility": {"campaign_seed": seed},
                "fault": {"kind": "bit_flip", "dtype": str(args.dtype)},
                "sweep": {
                    "trials": int(args.trials),
                    "regions": regions,
                    "target_counts": counts,
                },
            }
            np_dtype = np.float64 if str(args.dtype) == "float64" else np.float32
            buf = (
                np.linspace(1.0, 64.0, max(16, int(args.elements)), dtype=np_dtype)
                if args.elements is not None
                else None
            )
            res = client.run_campaign(spec, target_array=buf)

        if args.save_report is not None:
            client.export_report(res, Path(args.save_report), fmt="json")
        if args.save_replay is not None:
            export_replay_bundle(res, Path(args.save_replay))
        exported_fmt = (
            client.export_report(
                res,
                Path(args.out) if args.out is not None else None,
                fmt=str(args.format),
            )
            if args.format is not None
            else None
        )

    if bool(args.json):
        print(json.dumps(res.to_report_dict(), indent=2, sort_keys=True))
        return 0
    if exported_fmt is not None and args.out is None:
        print(exported_fmt, end="")
        return 0

    print(
        f"Campaign Matrix Completed: id={res.spec.campaign_id}, mode={res.spec.mode}, "
        f"run_id={res.run_id}, duration={res.duration_ms:.2f}ms"
    )
    print(
        f"  fault_reports={len(res.fault_reports)}, "
        f"stress_results={len(res.stress_results)}, "
        f"monte_carlo_cells={len(res.monte_carlo_summaries)}"
    )
    for cell in res.monte_carlo_summaries:
        ci = cell.non_finite_rate_ci95
        print(
            f"  cell region={cell.region:<10} trials={cell.trials_executed} "
            f"mean_rel_l2={cell.mean_relative_l2:.4e} "
            f"nf_ci95=[{ci.lower:.3f}, {ci.upper:.3f}]"
        )
    return 0


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register the ``kshar matrix`` campaign and sweep subcommand."""
    p_mat = subparsers.add_parser(
        "matrix",
        help="Run a TOML/JSON campaign profile or Cartesian parameter sweep matrix.",
    )
    p_mat.add_argument("--profile", help="Built-in profile name from profiles/.")
    p_mat.add_argument("--campaign", help="Path to custom TOML or JSON campaign file.")
    p_mat.add_argument("--regions", default="mantissa,exponent", help="Matrix bit regions.")
    p_mat.add_argument("--counts", default="1,2", help="Matrix k-shot target counts.")
    p_mat.add_argument("--trials", type=int, default=6, help="Trials per matrix cell.")
    p_mat.add_argument("--elements", type=int, default=None, help="Synthetic tensor size.")
    p_mat.add_argument("--dtype", default="float32", choices=("float32", "float64"))
    p_mat.add_argument("--seed", default=str(DEFAULT_SEED), help="Base deterministic seed.")
    p_mat.add_argument("--save-report", help="Write schema-validated JSON report to path.")
    p_mat.add_argument("--save-replay", help="Write deterministic replay bundle JSON to path.")
    p_mat.add_argument(
        "--format",
        choices=("json", "csv", "markdown", "prometheus"),
        help="Optional formatted export output.",
    )
    p_mat.add_argument("--out", help="Destination path for --format export.")
    p_mat.add_argument("--json", action="store_true", help="Emit JSON report payload.")
    return {"matrix": _handle_matrix}
