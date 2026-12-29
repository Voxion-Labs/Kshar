# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommands for hardware-stress kernels (`kshar stress`) and suites (`kshar bench`)."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable
from typing import Any

from kshar.api import VALID_STRESS_KINDS, KsharClient, StressRequest, StressResponse
from kshar.config import DEFAULT_SEED


def _print_stress_line(resp: StressResponse) -> None:
    print(
        f"  {resp.kind:<22} threads={resp.threads_used:<2} ops={resp.total_ops:<10} "
        f"ops/s={resp.ops_per_sec:>12.2f} bw={resp.gib_per_sec:>8.4f} GiB/s "
        f"elapsed={resp.elapsed_ns / 1e6:.2f}ms"
    )


def _handle_stress(args: argparse.Namespace) -> int:
    params: dict[str, Any] = {}
    if args.working_set_bytes is not None:
        params["working_set_bytes"] = int(args.working_set_bytes)
    if args.stride_bytes is not None:
        params["stride_bytes"] = int(args.stride_bytes)
    if args.primitive is not None:
        params["primitive"] = str(args.primitive)
    if args.taken_probability is not None:
        params["taken_probability"] = float(args.taken_probability)
    if args.vector_elements is not None:
        params["vector_elements"] = int(args.vector_elements)
    if bool(args.force_scalar):
        params["force_scalar"] = True
    if bool(args.padded_baseline):
        params["padded_baseline"] = True
    if args.num_pages is not None:
        params["num_pages"] = int(args.num_pages)

    req = StressRequest(
        kind=str(args.kind),
        threads=int(args.threads),
        duration_ms=int(args.duration_ms),
        max_iterations=int(args.max_iterations),
        seed=int(args.seed, 0),
        pin_threads=bool(args.pin_threads),
        params=params,
    )
    with KsharClient() as client:
        resp = client.run_stress(req)

    if bool(args.json):
        print(json.dumps(resp.to_dict(), indent=2, sort_keys=True))
        return 0

    print("Kshar Hardware Stress Result:")
    _print_stress_line(resp)
    return 0


def _handle_bench(args: argparse.Namespace) -> int:
    threads = int(args.threads)
    duration_ms = int(args.duration_ms)
    max_iters = int(args.max_iterations)
    seed = int(args.seed, 0)

    suite_specs = (
        StressRequest(
            kind="simd_throughput",
            threads=threads,
            duration_ms=duration_ms,
            max_iterations=max_iters,
            seed=seed,
            params={"vector_elements": 2048},
        ),
        StressRequest(
            kind="memory_bandwidth",
            threads=threads,
            duration_ms=duration_ms,
            max_iterations=max(16, max_iters // 64),
            seed=seed + 1,
            params={"working_set_bytes": 131_072},
        ),
        StressRequest(
            kind="false_sharing",
            threads=threads,
            duration_ms=duration_ms,
            max_iterations=max_iters,
            seed=seed + 2,
        ),
        StressRequest(
            kind="cache_ladder",
            threads=1,
            duration_ms=duration_ms,
            max_iterations=max_iters,
            seed=seed + 3,
        ),
    )

    results: list[StressResponse] = []
    with KsharClient() as client:
        for req in suite_specs:
            results.append(client.run_stress(req))
        ceiling = client.build_roofline([r.to_dict() for r in results])

    payload: dict[str, Any] = {
        "benchmarks": [r.to_dict() for r in results],
        "roofline": {
            "peak_compute_gflops": ceiling.peak_compute_gflops,
            "peak_bandwidth_gbps": ceiling.peak_bandwidth_gbps,
            "ridge_point_flops_per_byte": ceiling.ridge_point_flops_per_byte,
            "source": ceiling.source,
        },
    }

    if bool(args.json):
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0

    print("Kshar Microbenchmark Suite:")
    for item in results:
        _print_stress_line(item)
    if bool(args.roofline):
        print(
            f"Empirical Roofline ({ceiling.source}): "
            f"peak_compute={ceiling.peak_compute_gflops:.2f} GFLOP/s, "
            f"peak_bw={ceiling.peak_bandwidth_gbps:.2f} GiB/s, "
            f"ridge={ceiling.ridge_point_flops_per_byte:.3f} FLOP/B"
        )
    return 0


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register ``kshar stress`` and ``kshar bench`` subcommands."""
    p_stress = subparsers.add_parser(
        "stress",
        help="Execute an individual C++20 hardware-stress microkernel.",
    )
    p_stress.add_argument(
        "--kind",
        default="simd_throughput",
        choices=sorted(VALID_STRESS_KINDS),
        help="Stress kernel identifier.",
    )
    p_stress.add_argument("--threads", type=int, default=2, help="Worker thread count.")
    p_stress.add_argument("--duration-ms", type=int, default=15, help="Duration bound (ms).")
    p_stress.add_argument("--max-iterations", type=int, default=4096, help="Iteration cap.")
    p_stress.add_argument("--seed", default=str(DEFAULT_SEED), help="Deterministic seed.")
    p_stress.add_argument("--pin-threads", action="store_true", help="Pin workers to CPU cores.")
    p_stress.add_argument("--working-set-bytes", type=int, help="Buffer/working-set size.")
    p_stress.add_argument("--stride-bytes", type=int, help="Cache/page stride in bytes.")
    p_stress.add_argument(
        "--primitive",
        choices=("std_mutex", "spin_lock_ttas", "atomic_cas"),
        help="Synchronization primitive for lock_contention.",
    )
    p_stress.add_argument("--taken-probability", type=float, help="Branch taken probability.")
    p_stress.add_argument("--vector-elements", type=int, help="SIMD array element count.")
    p_stress.add_argument("--force-scalar", action="store_true", help="Force scalar SIMD baseline.")
    p_stress.add_argument("--padded-baseline", action="store_true", help="Pad counters to 64B.")
    p_stress.add_argument("--num-pages", type=int, help="Page count for tlb_pressure.")
    p_stress.add_argument("--json", action="store_true", help="Emit JSON output.")

    p_bench = subparsers.add_parser(
        "bench",
        help="Run the multi-kernel hardware benchmark suite and empirical Roofline estimate.",
    )
    p_bench.add_argument("--threads", type=int, default=2, help="Worker thread count.")
    p_bench.add_argument("--duration-ms", type=int, default=15, help="Duration per kernel (ms).")
    p_bench.add_argument("--max-iterations", type=int, default=4096, help="Iteration cap.")
    p_bench.add_argument("--seed", default=str(DEFAULT_SEED), help="Deterministic base seed.")
    p_bench.add_argument("--roofline", action="store_true", help="Print empirical Roofline model.")
    p_bench.add_argument("--json", action="store_true", help="Emit JSON output.")

    return {"stress": _handle_stress, "bench": _handle_bench}
