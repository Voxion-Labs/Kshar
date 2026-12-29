# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommands for host system inspection (`kshar info`) and diagnostics (`kshar doctor`)."""

from __future__ import annotations

import argparse
import importlib.util
import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

from kshar import core_available, require_core
from kshar.api import KsharClient


def _handle_info(args: argparse.Namespace) -> int:
    with KsharClient() as client:
        info = client.system_info()
        profiles = list(client.list_profiles())

    payload: dict[str, Any] = info.to_dict()
    payload["profiles"] = profiles

    if bool(args.json):
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0

    print(
        f"Kshar {info.kshar_version} (core={info.core_build_version}, abi={info.core_abi_version})"
    )
    print(f"  Platform    : {info.os} / {info.arch}")
    print(
        f"  CPU Cores   : {info.physical_cores} physical / {info.logical_cores} logical "
        f"(NUMA={info.numa_nodes})"
    )
    print(
        f"  Caches      : L1d={info.l1d_bytes // 1024}KiB, L2={info.l2_bytes // 1024}KiB, "
        f"L3={info.l3_bytes // (1024 * 1024)}MiB, Line={info.cache_line_bytes}B"
    )
    print(f"  SIMD ISA    : AVX2={info.has_avx2}, NEON={info.has_neon}")
    ram_mib = info.total_ram_bytes // (1024 * 1024)
    print(f"  Memory/Page : RAM={ram_mib}MiB, Page={info.page_size_bytes}B")
    print(
        f"  Sensors     : RSS={info.process_rss_bytes / (1024 * 1024):.2f}MiB, "
        f"Temp={info.cpu_temp_celsius:.1f}C, Freq={info.cpu_freq_mhz:.1f}MHz"
    )
    print(f"  Profiles    : {', '.join(profiles) if profiles else '<none>'}")
    return 0


def _handle_doctor(args: argparse.Namespace) -> int:
    checks: list[dict[str, Any]] = []
    hard_fail = False

    core_ok = core_available()
    checks.append(
        {
            "check": "native_core",
            "status": "pass" if core_ok else "fail",
            "detail": "kshar._core loaded" if core_ok else "kshar._core unavailable",
        }
    )
    if not core_ok:
        hard_fail = True

    if core_ok:
        core = require_core()
        topo = core.probe_topology()
        cal = core.timer_calibration()
        t0 = int(core.monotonic_ns())
        t1 = int(core.monotonic_ns())
        timer_ok = cal.ticks_per_sec > 0 and t1 >= t0
        checks.append(
            {
                "check": "hal_topology_and_timer",
                "status": "pass" if timer_ok else "fail",
                "detail": (
                    f"cores={topo.logical_cores}, cache_line={topo.cache_line_bytes}B, "
                    f"clock={core.clock_source_name(cal.source)}"
                ),
            }
        )
        if not timer_ok:
            hard_fail = True

    repo_root = Path(__file__).resolve().parent.parent.parent
    schemas_ok = all(
        (repo_root / "schemas" / name).is_file()
        for name in (
            "campaign_v1.schema.json",
            "plugin_manifest_v1.schema.json",
            "report_v1.schema.json",
        )
    )
    checks.append(
        {
            "check": "schemas",
            "status": "pass" if schemas_ok else "warn",
            "detail": "v1 JSON schemas present" if schemas_ok else "schemas directory incomplete",
        }
    )

    for opt_pkg in ("numpy", "jsonschema", "torch", "onnxruntime"):
        found = importlib.util.find_spec(opt_pkg) is not None
        checks.append(
            {
                "check": f"pkg_{opt_pkg}",
                "status": "pass" if found else ("fail" if opt_pkg == "numpy" else "warn"),
                "detail": "installed" if found else "not installed",
            }
        )
        if opt_pkg == "numpy" and not found:
            hard_fail = True

    overall_ok = not hard_fail and (
        not bool(args.strict) or all(c["status"] == "pass" for c in checks)
    )
    report = {"healthy": overall_ok, "checks": checks}

    if bool(args.json):
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0 if overall_ok else 1

    print(f"Kshar Environment Doctor: {'HEALTHY' if overall_ok else 'ISSUES DETECTED'}")
    for c in checks:
        tag = str(c["status"]).upper()
        print(f"  [{tag:<4}] {c['check']:<24} {c['detail']}")
    return 0 if overall_ok else 1


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register ``kshar info`` and ``kshar doctor`` subcommands."""
    p_info = subparsers.add_parser("info", help="Display host CPU, cache, ISA, and sensor info.")
    p_info.add_argument("--json", action="store_true", help="Emit machine-readable JSON output.")

    p_doc = subparsers.add_parser("doctor", help="Verify Kshar native core and runtime health.")
    p_doc.add_argument("--json", action="store_true", help="Emit machine-readable JSON output.")
    p_doc.add_argument(
        "--strict",
        action="store_true",
        help="Fail even if optional packages like torch/onnxruntime are missing.",
    )
    return {"info": _handle_info, "doctor": _handle_doctor}
