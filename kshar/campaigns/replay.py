# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Deterministic replay bundle export, verification, and bit-exact equivalence checks."""

from __future__ import annotations

import hashlib
import json
import math
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from numpy.typing import NDArray

from kshar.campaigns.loader import canonical_json_bytes, compute_config_digest
from kshar.campaigns.runner import CampaignExecutionResult, run_campaign
from kshar.exceptions import KsharTraceError, KsharValidationError
from kshar.ml.base_adapter import BaseModelAdapter


@dataclass(frozen=True, slots=True)
class ReplayBundle:
    """Self-contained reproducible campaign bundle storing exact inputs and expected digests."""

    schema_version: int
    campaign_id: str
    seed: int
    config_digest_sha256: str
    campaign_spec: dict[str, Any]
    expected_fault_fingerprint_sha256: str
    expected_stress_checksums: tuple[int, ...]
    expected_ml_top_target: str | None
    expected_ml_top_score: float | None
    raw_bundle: dict[str, Any]


@dataclass(frozen=True, slots=True)
class ReplayVerificationResult:
    """Comparison outcome verifying deterministic re-execution against a ``ReplayBundle``."""

    matched: bool
    discrepancies: tuple[str, ...]
    original_config_digest: str
    replayed_config_digest: str
    replayed_result: CampaignExecutionResult


def compute_fault_fingerprint(result: CampaignExecutionResult) -> str:
    """Compute SHA-256 over deterministic bit/element counters across all fault reports."""
    rows = [
        {
            "target_name": r.target_name,
            "dtype": r.dtype,
            "total_elements": r.total_elements,
            "elements_mutated": r.elements_mutated,
            "bits_flipped": r.bits_flipped,
            "nan_inf_induced": r.nan_inf_induced,
            "subnormals_induced": r.subnormals_induced,
            "seed": r.seed,
        }
        for r in result.fault_reports
    ]
    encoded = json.dumps(rows, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode(
        "utf-8"
    )
    return hashlib.sha256(encoded).hexdigest()


def build_replay_bundle(result: CampaignExecutionResult) -> ReplayBundle:
    """Construct an immutable ``ReplayBundle`` from a completed ``CampaignExecutionResult``."""
    fault_fp = compute_fault_fingerprint(result)
    stress_csums = tuple(s.checksum for s in result.stress_results)
    top_target = result.ml_report.most_sensitive_target if result.ml_report is not None else None
    top_score = (
        result.ml_report.layers[0].sensitivity_score
        if result.ml_report is not None and result.ml_report.layers
        else None
    )
    raw: dict[str, Any] = {
        "schema_version": 1,
        "campaign_id": result.spec.campaign_id,
        "seed": result.spec.seed,
        "config_digest_sha256": result.spec.config_digest_sha256,
        "campaign_spec": result.spec.raw,
        "expected_fault_fingerprint_sha256": fault_fp,
        "expected_stress_checksums": list(stress_csums),
        "expected_ml_top_target": top_target,
        "expected_ml_top_score": top_score,
    }
    return ReplayBundle(
        schema_version=1,
        campaign_id=result.spec.campaign_id,
        seed=result.spec.seed,
        config_digest_sha256=result.spec.config_digest_sha256,
        campaign_spec=dict(result.spec.raw),
        expected_fault_fingerprint_sha256=fault_fp,
        expected_stress_checksums=stress_csums,
        expected_ml_top_target=top_target,
        expected_ml_top_score=top_score,
        raw_bundle=raw,
    )


def export_replay_bundle(result: CampaignExecutionResult, out_path: str | Path) -> Path:
    """Write a canonical deterministic replay JSON bundle to ``out_path``."""
    bundle = build_replay_bundle(result)
    dest = Path(out_path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(
        canonical_json_bytes(bundle.raw_bundle).decode("utf-8") + "\n",
        encoding="utf-8",
    )
    return dest


def load_replay_bundle(path: str | Path) -> ReplayBundle:
    """Load and cryptographically verify integrity of a saved ``ReplayBundle``."""
    bundle_path = Path(path)
    if not bundle_path.is_file():
        raise KsharTraceError(f"Replay bundle file not found: {bundle_path}")
    try:
        parsed = json.loads(bundle_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise KsharTraceError(f"Corrupt replay bundle JSON '{bundle_path}': {exc}") from exc

    if not isinstance(parsed, dict) or parsed.get("schema_version") != 1:
        raise KsharValidationError(f"Invalid replay bundle schema_version in '{bundle_path}'")

    spec_obj = parsed.get("campaign_spec")
    if not isinstance(spec_obj, dict):
        raise KsharValidationError("Replay bundle missing 'campaign_spec' object")

    recorded_digest = str(parsed.get("config_digest_sha256", ""))
    actual_digest = compute_config_digest(spec_obj)
    if recorded_digest != actual_digest:
        raise KsharTraceError(
            f"Replay bundle digest mismatch: recorded={recorded_digest}, actual={actual_digest}"
        )

    raw_csums = parsed.get("expected_stress_checksums", [])
    stress_csums = tuple(int(c) for c in raw_csums) if isinstance(raw_csums, list) else ()
    top_target_raw = parsed.get("expected_ml_top_target")
    top_score_raw = parsed.get("expected_ml_top_score")

    return ReplayBundle(
        schema_version=1,
        campaign_id=str(parsed.get("campaign_id", "")),
        seed=int(parsed.get("seed", 0)),
        config_digest_sha256=recorded_digest,
        campaign_spec=dict(spec_obj),
        expected_fault_fingerprint_sha256=str(parsed.get("expected_fault_fingerprint_sha256", "")),
        expected_stress_checksums=stress_csums,
        expected_ml_top_target=str(top_target_raw) if top_target_raw is not None else None,
        expected_ml_top_score=float(top_score_raw) if top_score_raw is not None else None,
        raw_bundle=dict(parsed),
    )


def replay_campaign(
    bundle_or_path: ReplayBundle | str | Path,
    *,
    model_adapter: BaseModelAdapter | None = None,
    model_inputs: Any = None,
    target_array: NDArray[Any] | None = None,
    verify_stress_checksums: bool = False,
) -> ReplayVerificationResult:
    """Re-execute a ``ReplayBundle`` and verify deterministic reproducibility invariants."""
    bundle = (
        bundle_or_path
        if isinstance(bundle_or_path, ReplayBundle)
        else load_replay_bundle(bundle_or_path)
    )
    replayed = run_campaign(
        bundle.campaign_spec,
        model_adapter=model_adapter,
        model_inputs=model_inputs,
        target_array=target_array,
    )
    discrepancies: list[str] = []

    if replayed.spec.config_digest_sha256 != bundle.config_digest_sha256:
        discrepancies.append(
            f"Config digest drift: {bundle.config_digest_sha256} != "
            f"{replayed.spec.config_digest_sha256}"
        )

    replayed_fp = compute_fault_fingerprint(replayed)
    if replayed_fp != bundle.expected_fault_fingerprint_sha256:
        discrepancies.append(
            f"Fault fingerprint mismatch: expected={bundle.expected_fault_fingerprint_sha256}, "
            f"actual={replayed_fp}"
        )

    if verify_stress_checksums:
        actual_csums = tuple(s.checksum for s in replayed.stress_results)
        if actual_csums != bundle.expected_stress_checksums:
            discrepancies.append(
                f"Stress checksum mismatch: expected={bundle.expected_stress_checksums}, "
                f"actual={actual_csums}"
            )

    if bundle.expected_ml_top_target is not None:
        actual_top = (
            replayed.ml_report.most_sensitive_target if replayed.ml_report is not None else None
        )
        if actual_top != bundle.expected_ml_top_target:
            discrepancies.append(
                f"ML top sensitive target changed: {bundle.expected_ml_top_target} != {actual_top}"
            )

    if (
        bundle.expected_ml_top_score is not None
        and replayed.ml_report is not None
        and replayed.ml_report.layers
    ):
        actual_score = replayed.ml_report.layers[0].sensitivity_score
        if not math.isclose(
            actual_score, bundle.expected_ml_top_score, rel_tol=1e-9, abs_tol=1e-12
        ):
            discrepancies.append(
                f"ML top score drift: {bundle.expected_ml_top_score} != {actual_score}"
            )

    return ReplayVerificationResult(
        matched=(len(discrepancies) == 0),
        discrepancies=tuple(discrepancies),
        original_config_digest=bundle.config_digest_sha256,
        replayed_config_digest=replayed.spec.config_digest_sha256,
        replayed_result=replayed,
    )
