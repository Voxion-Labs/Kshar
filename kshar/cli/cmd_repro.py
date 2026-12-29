# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommand for cryptographic verification and replay (`kshar repro`)."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

from kshar.api import KsharClient
from kshar.campaigns import load_replay_bundle, replay_campaign, save_report_json
from kshar.exceptions import KsharValidationError


def _handle_repro(args: argparse.Namespace) -> int:
    bundle_path = Path(args.bundle)
    if not bundle_path.is_file():
        raise KsharValidationError(f"Replay bundle file not found: {bundle_path}")

    bundle = load_replay_bundle(bundle_path)
    verification = replay_campaign(
        bundle,
        verify_stress_checksums=bool(args.verify_stress_checksums),
    )

    if args.save_report is not None:
        save_report_json(verification.replayed_result, Path(args.save_report))

    payload: dict[str, Any] = {
        "campaign_id": bundle.campaign_id,
        "seed": bundle.seed,
        "matched": verification.matched,
        "original_config_digest": verification.original_config_digest,
        "replayed_config_digest": verification.replayed_config_digest,
        "discrepancies": list(verification.discrepancies),
        "replayed_run_id": verification.replayed_result.run_id,
    }
    if bool(args.json):
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0 if verification.matched else 1

    with KsharClient():
        status_word = "MATCHED" if verification.matched else "MISMATCH"
        print(
            f"Replay Verification [{status_word}]: campaign={bundle.campaign_id}, "
            f"seed={bundle.seed}, digest={bundle.config_digest_sha256[:16]}..."
        )
        for item in verification.discrepancies:
            print(f"  DISCREPANCY: {item}")
    return 0 if verification.matched else 1


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register the ``kshar repro`` replay verification subcommand."""
    p_repro = subparsers.add_parser(
        "repro",
        help="Verify and deterministically replay a saved .json replay bundle.",
    )
    p_repro.add_argument("--bundle", required=True, help="Path to replay bundle JSON file.")
    p_repro.add_argument(
        "--verify-stress-checksums",
        action="store_true",
        help="Require deterministic stress-kernel checksums to match exactly.",
    )
    p_repro.add_argument("--save-report", help="Optionally persist replayed report JSON.")
    p_repro.add_argument("--json", action="store_true", help="Emit JSON result.")
    return {"repro": _handle_repro}
