#!/usr/bin/env python3
# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Environment inspection and optional dependency bootstrap utility for Kshar."""

from __future__ import annotations

import argparse
import importlib.util
import platform
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

TOOLS = ("git", "cmake", "ninja", "clang++", "g++", "cl", "clang-format", "clang-tidy")
PYTHON_MODULES = (
    "nanobind",
    "scikit_build_core",
    "numpy",
    "torch",
    "onnxruntime",
    "pytest",
    "ruff",
    "mypy",
    "jsonschema",
)


def probe_environment() -> dict[str, object]:
    tool_status = {name: shutil.which(name) for name in TOOLS}
    module_status = {
        mod: (importlib.util.find_spec(mod) is not None) for mod in PYTHON_MODULES
    }
    return {
        "os": platform.system(),
        "machine": platform.machine(),
        "python_version": platform.python_version(),
        "python_ok": sys.version_info >= (3, 11),
        "tools": tool_status,
        "python_modules": module_status,
    }


def install_python_deps(extras: list[str]) -> int:
    pyproject = ROOT / "pyproject.toml"
    if not pyproject.is_file() or pyproject.stat().st_size == 0:
        print("ERROR: pyproject.toml is not populated yet.", file=sys.stderr)
        return 1
    target = f".[{','.join(extras)}]" if extras else "."
    cmd = [sys.executable, "-m", "pip", "install", "--no-build-isolation", "-e", target]
    return subprocess.call(cmd, cwd=ROOT)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Inspect local toolchain readiness or explicitly install Python extras."
    )
    parser.add_argument(
        "--install-python-deps",
        action="store_true",
        help="Explicitly run editable pip install for Kshar Python dependencies.",
    )
    parser.add_argument(
        "--extras",
        nargs="*",
        default=["dev"],
        help="Optional pyproject extras when --install-python-deps is passed (default: dev).",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    report = probe_environment()

    print(f"Platform : {report['os']} ({report['machine']})")
    print(f"Python   : {report['python_version']} (ok={report['python_ok']})")
    print("Native Tools:")
    tools = report["tools"]
    if isinstance(tools, dict):
        for name, path in tools.items():
            print(f"  {name:<14} : {path if path else 'not found'}")
    print("Python Modules:")
    modules = report["python_modules"]
    if isinstance(modules, dict):
        for name, present in modules.items():
            print(f"  {name:<18} : {'present' if present else 'missing'}")

    if args.install_python_deps:
        return install_python_deps(list(args.extras))
    return 0 if report["python_ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
