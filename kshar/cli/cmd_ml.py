# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommand for ML layer and bit-region sensitivity scans (`kshar ml`)."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable, Mapping
from pathlib import Path
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar.api import KsharClient
from kshar.campaigns import run_campaign
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError
from kshar.ml import SensitivityScanConfig, scan_bit_region_sensitivity


def _synthetic_mlp_forward(params: Mapping[str, NDArray[Any]], x: NDArray[Any]) -> NDArray[Any]:
    h = np.maximum(0.0, x @ params["fc1.weight"] + params["fc1.bias"])
    logits: NDArray[Any] = h @ params["fc2.weight"] + params["fc2.bias"]
    return logits


def _build_demo_mlp(
    *,
    input_dim: int,
    hidden_dim: int,
    num_classes: int,
    batch_size: int,
    seed: int,
) -> tuple[dict[str, NDArray[Any]], NDArray[Any]]:
    if input_dim < 1 or hidden_dim < 1 or num_classes < 2 or batch_size < 1:
        raise KsharValidationError(
            "Expected input_dim >= 1, hidden_dim >= 1, num_classes >= 2, batch_size >= 1"
        )
    rng = np.random.default_rng(seed)
    params: dict[str, NDArray[Any]] = {
        "fc1.weight": rng.normal(0.0, 0.75, size=(input_dim, hidden_dim)).astype(np.float32),
        "fc1.bias": np.full(hidden_dim, 1.5, dtype=np.float32),
        "fc2.weight": rng.normal(0.0, 0.35, size=(hidden_dim, num_classes)).astype(np.float32),
        "fc2.bias": np.zeros(num_classes, dtype=np.float32),
    }
    x = rng.normal(0.0, 1.0, size=(batch_size, input_dim)).astype(np.float32)
    return params, x


def _handle_ml(args: argparse.Namespace) -> int:
    seed = int(args.seed, 0)
    params, x = _build_demo_mlp(
        input_dim=int(args.input_dim),
        hidden_dim=int(args.hidden_dim),
        num_classes=int(args.num_classes),
        batch_size=int(args.batch_size),
        seed=seed,
    )

    with KsharClient() as client:
        adapter = client.numpy_adapter(params, _synthetic_mlp_forward)
        if args.onnx_model is not None:
            adapter_onnx = client.onnx_adapter(
                Path(args.onnx_model),
                input_tensors={"input": x},
                mutate_initializers=False,
            )
            active_adapter: Any = adapter_onnx
            active_inputs: Any = None
        else:
            active_adapter = adapter
            active_inputs = x

        targets = (
            [t.strip() for t in str(args.targets).split(",") if t.strip()]
            if args.targets is not None
            else None
        )
        cfg = SensitivityScanConfig(
            region=str(args.region),
            bits_per_element=int(args.bits_per_element),
            injection_rate=float(args.rate),
            target_count=int(args.count),
            trials_per_target=int(args.trials),
            base_seed=seed,
        )
        report = client.scan_sensitivity(
            active_adapter, active_inputs, config=cfg, target_names=targets
        )

        region_profile: dict[str, Any] = {}
        if bool(args.bit_regions) and report.most_sensitive_target is not None:
            prof = scan_bit_region_sensitivity(
                active_adapter,
                active_inputs,
                report.most_sensitive_target,
                trials_per_region=max(2, int(args.trials)),
                target_count=max(1, int(args.count)),
                base_seed=seed,
            )
            region_profile = {
                rname: {
                    "sensitivity_score": s.sensitivity_score,
                    "mean_relative_l2": s.mean_relative_l2,
                    "non_finite_trial_rate": s.non_finite_trial_rate,
                }
                for rname, s in prof.items()
            }

        if args.save_report is not None:
            camp_payload: dict[str, Any] = {
                "schema_version": 1,
                "campaign": {
                    "id": "kshar.cli.ml_scan",
                    "name": "CLI ML Sensitivity Scan",
                    "mode": "ml_sensitivity",
                },
                "reproducibility": {"campaign_seed": seed},
                "fault": {
                    "kind": "bit_flip",
                    "region": str(args.region),
                    "bits_per_element": int(args.bits_per_element),
                    "injection_rate": float(args.rate),
                    "target_count": int(args.count),
                },
                "ml": {
                    "backend": active_adapter.backend_name,
                    "trials_per_target": int(args.trials),
                },
            }
            camp_res = run_campaign(
                camp_payload, model_adapter=active_adapter, model_inputs=active_inputs
            )
            client.export_report(camp_res, Path(args.save_report), fmt="json")

    payload: dict[str, Any] = {
        "backend": report.backend_name,
        "most_sensitive_target": report.most_sensitive_target,
        "total_trials": report.total_trials,
        "total_nan_inf_trials": report.total_nan_inf_trials,
        "layers": [
            {
                "rank": layer.rank,
                "target_name": layer.target_name,
                "dtype": layer.dtype,
                "numel": layer.numel,
                "mean_relative_l2": layer.mean_relative_l2,
                "mean_kl_divergence": layer.mean_kl_divergence,
                "mean_topk_flip_rate": layer.mean_topk_flip_rate,
                "non_finite_trial_rate": layer.non_finite_trial_rate,
                "sensitivity_score": layer.sensitivity_score,
            }
            for layer in report.layers
        ],
    }
    if region_profile:
        payload["bit_region_profile"] = region_profile

    if bool(args.json):
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0

    print(
        f"ML Sensitivity Scan ({report.backend_name}, trials={report.total_trials}, "
        f"most_sensitive={report.most_sensitive_target})"
    )
    for layer in report.layers:
        print(
            f"  [#{layer.rank}] {layer.target_name:<14} rel_l2={layer.mean_relative_l2:.4e} "
            f"nf={layer.non_finite_trial_rate:.1%} score={layer.sensitivity_score:.4e}"
        )
    if region_profile:
        print(f"Bit-Region Profile ({report.most_sensitive_target}):")
        for rname, stats in region_profile.items():
            print(
                f"  region={rname:<12} score={stats['sensitivity_score']:.4e} "
                f"nf={stats['non_finite_trial_rate']:.1%}"
            )
    return 0


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register the ``kshar ml`` sensitivity scan subcommand."""
    p_ml = subparsers.add_parser(
        "ml",
        help="Run per-layer ML numerical sensitivity and bit-region fragility scans.",
    )
    p_ml.add_argument("--onnx-model", help="Optional .onnx model path (requires onnxruntime).")
    p_ml.add_argument("--targets", help="Comma-separated target names to scan.")
    p_ml.add_argument("--region", default="exponent", help="BitRegion target.")
    p_ml.add_argument("--bits-per-element", type=int, default=1, help="Bit flips per element.")
    p_ml.add_argument("--rate", type=float, default=0.0, help="Element mutation probability.")
    p_ml.add_argument("--count", type=int, default=2, help="k-shot element target count.")
    p_ml.add_argument("--trials", type=int, default=6, help="Monte Carlo trials per layer.")
    p_ml.add_argument("--input-dim", type=int, default=16, help="Demo MLP input width.")
    p_ml.add_argument("--hidden-dim", type=int, default=32, help="Demo MLP hidden width.")
    p_ml.add_argument("--num-classes", type=int, default=8, help="Demo MLP class count.")
    p_ml.add_argument("--batch-size", type=int, default=16, help="Demo evaluation batch size.")
    p_ml.add_argument("--bit-regions", action="store_true", help="Also sweep IEEE-754 bit regions.")
    p_ml.add_argument("--save-report", help="Write schema-validated report JSON to path.")
    p_ml.add_argument("--seed", default=str(DEFAULT_SEED), help="Base deterministic 64-bit seed.")
    p_ml.add_argument("--json", action="store_true", help="Emit JSON output.")
    return {"ml": _handle_ml}
