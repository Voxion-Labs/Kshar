# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Benchmark C++20 zero-copy fault-injection throughput and Python dispatch overhead."""

from __future__ import annotations

import argparse
import json
import sys
import time
from dataclasses import asdict, dataclass

import numpy as np

from kshar import core_available, core_build_version, require_core
from kshar.ml.base_adapter import inject_host_buffer


@dataclass(frozen=True, slots=True)
class InjectorBenchmarkResult:
    """Throughput and per-operation latency metrics for C++20 tensor fault injection."""

    core_version: str
    dtype: str
    region: str
    elements: int
    iterations: int
    injection_rate: float
    total_wall_ns: int
    total_cpp_ns: int
    mean_wall_ns: float
    mean_cpp_ns: float
    dispatch_overhead_ns: float
    elements_per_sec: float
    throughput_gib_per_sec: float


def run_benchmark(
    *,
    elements: int,
    iterations: int,
    injection_rate: float,
    dtype_name: str,
    region: str,
    seed: int,
) -> InjectorBenchmarkResult:
    """Execute timed fault-injection iterations over an allocated NumPy host buffer."""
    dtype = np.dtype(dtype_name)
    buf = np.linspace(-2.5, 2.5, elements, dtype=dtype)
    elem_bytes = buf.itemsize

    # Warm-up pass prior to timed measurement.
    inject_host_buffer(
        buf,
        target_name="bench_tensor",
        region=region,
        injection_rate=injection_rate,
        seed=seed,
    )

    total_cpp_ns = 0
    t0 = time.perf_counter_ns()
    for step in range(iterations):
        outcome = inject_host_buffer(
            buf,
            target_name="bench_tensor",
            region=region,
            injection_rate=injection_rate,
            seed=seed + step,
        )
        total_cpp_ns += outcome.elapsed_ns
    t1 = time.perf_counter_ns()

    total_wall_ns = max(1, t1 - t0)
    mean_wall_ns = float(total_wall_ns) / float(iterations)
    mean_cpp_ns = float(total_cpp_ns) / float(iterations)
    overhead_ns = max(0.0, mean_wall_ns - mean_cpp_ns)

    total_elements = float(elements) * float(iterations)
    wall_seconds = float(total_wall_ns) / 1e9
    elements_per_sec = total_elements / wall_seconds
    gib_per_sec = (total_elements * float(elem_bytes)) / (wall_seconds * float(1 << 30))

    return InjectorBenchmarkResult(
        core_version=core_build_version(),
        dtype=str(dtype),
        region=region,
        elements=elements,
        iterations=iterations,
        injection_rate=injection_rate,
        total_wall_ns=total_wall_ns,
        total_cpp_ns=total_cpp_ns,
        mean_wall_ns=mean_wall_ns,
        mean_cpp_ns=mean_cpp_ns,
        dispatch_overhead_ns=overhead_ns,
        elements_per_sec=elements_per_sec,
        throughput_gib_per_sec=gib_per_sec,
    )


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Benchmark Kshar C++20 zero-copy fault injector overhead and throughput."
    )
    parser.add_argument("--elements", type=int, default=262_144, help="Elements per tensor.")
    parser.add_argument("--iterations", type=int, default=200, help="Measured loop count.")
    parser.add_argument("--rate", type=float, default=0.001, help="Bit-flip probability [0, 1].")
    parser.add_argument("--dtype", default="float32", choices=("float32", "float64", "float16"))
    parser.add_argument("--region", default="exponent", help="BitRegion name.")
    parser.add_argument("--seed", type=int, default=2026, help="Base deterministic seed.")
    parser.add_argument("--json", action="store_true", help="Emit JSON result.")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = _parse_args(argv)
    if not core_available():
        require_core()

    result = run_benchmark(
        elements=args.elements,
        iterations=args.iterations,
        injection_rate=args.rate,
        dtype_name=args.dtype,
        region=args.region,
        seed=args.seed,
    )
    if args.json:
        print(json.dumps(asdict(result), indent=2))
        return 0

    print(
        f"Kshar Injector Benchmark (core={result.core_version}, dtype={result.dtype}, "
        f"region={result.region})"
    )
    print(f"  Tensor Size          : {result.elements} elements x {result.iterations} iters")
    print(f"  Mean Wall / Call     : {result.mean_wall_ns / 1000.0:.2f} us")
    print(f"  Mean C++ Kernel Time : {result.mean_cpp_ns / 1000.0:.2f} us")
    print(f"  Python Dispatch OvHd : {result.dispatch_overhead_ns / 1000.0:.2f} us")
    print(f"  Scan Throughput      : {result.elements_per_sec / 1e6:.2f} Melem/s")
    print(f"  Memory Bandwidth Eq  : {result.throughput_gib_per_sec:.3f} GiB/s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
