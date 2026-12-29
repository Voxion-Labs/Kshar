# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommand for deterministic IEEE-754 and integer fault injection (`kshar fault`)."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

import numpy as np

from kshar.api import (
    VALID_BIT_REGIONS,
    VALID_DTYPES,
    FaultRequest,
    FaultResponse,
    KsharClient,
)
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError
from kshar.plugins import compute_array_digest_u64


def _parse_shape(raw_shape: str) -> tuple[int, ...]:
    parts = [p.strip() for p in raw_shape.replace("x", ",").split(",") if p.strip()]
    if not parts:
        raise KsharValidationError(f"Invalid tensor shape specification: '{raw_shape}'")
    return tuple(int(p) for p in parts)


def _handle_fault(args: argparse.Namespace) -> int:
    with KsharClient() as client:
        if args.input is not None:
            in_path = Path(args.input)
            if not in_path.is_file():
                raise KsharValidationError(f"Input tensor file not found: {in_path}")
            arr = np.load(in_path)
            if not arr.flags.writeable:
                arr = arr.copy()
            outcome, drift = client.inject_array(
                arr,
                region=str(args.region),
                explicit_bit_index=int(args.explicit_bit),
                bits_per_element=int(args.bits_per_element),
                injection_rate=float(args.rate),
                target_count=int(args.count),
                seed=int(args.seed, 0),
                target_name=in_path.name,
            )
            if args.output is not None:
                out_path = Path(args.output)
                out_path.parent.mkdir(parents=True, exist_ok=True)
                np.save(out_path, arr)
            resp = FaultResponse(
                status="ok",
                dtype=outcome.dtype,
                total_elements=outcome.total_elements,
                elements_mutated=outcome.elements_mutated,
                bits_flipped=outcome.bits_flipped,
                nan_inf_induced=outcome.nan_inf_induced,
                subnormals_induced=outcome.subnormals_induced,
                elapsed_ns=outcome.elapsed_ns,
                seed=outcome.seed,
                relative_l2=drift.relative_l2,
                max_ulp_distance=drift.max_ulp_distance,
                digest_u64=compute_array_digest_u64(arr),
            )
        else:
            req = FaultRequest(
                shape=_parse_shape(str(args.shape)),
                dtype=str(args.dtype),
                region=str(args.region),
                explicit_bit_index=int(args.explicit_bit),
                bits_per_element=int(args.bits_per_element),
                injection_rate=float(args.rate),
                target_count=int(args.count),
                seed=int(args.seed, 0),
            )
            resp = client.run_fault_request(req)

    if bool(args.json):
        print(json.dumps(resp.to_dict(), indent=2, sort_keys=True))
        return 0

    print(
        f"Fault Injection ({resp.dtype}, total={resp.total_elements}, "
        f"mutated={resp.elements_mutated}, bits={resp.bits_flipped})"
    )
    print(f"  NaN/Inf Induced : {resp.nan_inf_induced}")
    print(f"  Subnormals      : {resp.subnormals_induced}")
    rel_text = f"{resp.relative_l2:.6e}" if resp.relative_l2 is not None else "nan"
    print(f"  Relative L2     : {rel_text}")
    print(f"  Max ULP Drift   : {resp.max_ulp_distance}")
    print(f"  Elapsed         : {resp.elapsed_ns} ns | Digest=0x{resp.digest_u64:016x}")
    return 0


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register the ``kshar fault`` subcommand."""
    p_fault = subparsers.add_parser(
        "fault",
        help="Run zero-copy C++20 IEEE-754 or integer bit-flip fault injection.",
    )
    p_fault.add_argument("--input", help="Optional .npy tensor file to mutate.")
    p_fault.add_argument("--output", help="Optional output .npy path when --input is given.")
    p_fault.add_argument("--shape", default="1024", help="Tensor shape, e.g. '64,64' or '1024'.")
    p_fault.add_argument(
        "--dtype",
        default="float32",
        choices=sorted(VALID_DTYPES - {"bfloat16"}),
        help="Host buffer data type.",
    )
    p_fault.add_argument(
        "--region",
        default="exponent",
        choices=sorted(VALID_BIT_REGIONS),
        help="Target IEEE-754 bit region.",
    )
    p_fault.add_argument(
        "--bits-per-element", type=int, default=1, help="Bits flipped per element."
    )
    p_fault.add_argument("--rate", type=float, default=0.0, help="Per-element flip rate [0, 1].")
    p_fault.add_argument("--count", type=int, default=1, help="Exact k-shot element target count.")
    p_fault.add_argument("--explicit-bit", type=int, default=0, help="Bit index for explicit_bit.")
    p_fault.add_argument(
        "--seed",
        default=str(DEFAULT_SEED),
        help="64-bit deterministic seed (decimal or 0x hex).",
    )
    p_fault.add_argument("--json", action="store_true", help="Emit JSON result.")
    return {"fault": _handle_fault}
