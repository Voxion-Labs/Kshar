#!/usr/bin/env python3
# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Repository policy, schema, license-header, and build-readiness verifier."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
POLICY_PATH = ROOT / ".github" / "voxion-bot" / "policy.json"

CORE_HEADER_GUARD_PATHS = (
    "core/include/kshar/export.h",
    "core/include/kshar/types.hpp",
    "core/include/kshar/hal.hpp",
    "core/include/kshar/watchdog.hpp",
    "core/include/kshar/fault.hpp",
    "core/include/kshar/stress.hpp",
    "core/include/kshar/telemetry.hpp",
    "core/include/kshar/kshar.hpp",
    "core/include/kshar/kshar_c_api.h",
    "core/include/kshar/plugin_abi.hpp",
    "core/bindings/module.cpp",
    "apps/kshar-cli/main.cpp",
    "kshar/__init__.py",
)


def _git_tracked_files() -> list[str]:
    out = subprocess.check_output(
        ["git", "ls-files"],
        cwd=ROOT,
        text=True,
    )
    return [line.strip() for line in out.splitlines() if line.strip()]


def verify_license(policy: dict[str, object]) -> list[str]:
    errors: list[str] = []
    lic_cfg = policy.get("license")
    if not isinstance(lic_cfg, dict):
        return ["policy.json missing 'license' object"]
    lic_rel = str(lic_cfg.get("path", "LICENSE"))
    expected = str(lic_cfg.get("sha256", ""))
    lic_path = ROOT / lic_rel
    if not lic_path.is_file():
        return [f"missing license file: {lic_rel}"]
    actual = hashlib.sha256(lic_path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
    if actual != expected:
        errors.append(f"LICENSE SHA-256 mismatch: expected {expected}, got {actual}")
    return errors


def _as_str_list(value: object) -> list[str]:
    if isinstance(value, list):
        return [str(x) for x in value]
    return []


def verify_zero_forbidden(tracked: list[str], policy: dict[str, object]) -> list[str]:
    errors: list[str] = []
    forb_ext = {x.lower() for x in _as_str_list(policy.get("forbidden_extensions"))}
    forb_names = set(_as_str_list(policy.get("forbidden_filenames")))
    forb_dirs = set(_as_str_list(policy.get("forbidden_directories")))

    for rel in tracked:
        p = Path(rel)
        if any(part in forb_dirs for part in p.parts):
            errors.append(f"forbidden directory in tracked path: {rel}")
        if p.name in forb_names or p.suffix.lower() in forb_ext:
            errors.append(f"forbidden language/dependency file: {rel}")

    kshar_dir = ROOT / "kshar"
    if kshar_dir.is_dir():
        for html_file in kshar_dir.rglob("*.html"):
            if html_file.stat().st_size > 0:
                text = html_file.read_text(encoding="utf-8", errors="replace").lower()
                if "<script" in text:
                    rel = html_file.relative_to(ROOT).as_posix()
                    errors.append(f"forbidden <script> tag in template: {rel}")
    return errors


def verify_structured_configs(tracked: list[str]) -> list[str]:
    errors: list[str] = []
    for rel in tracked:
        fp = ROOT / rel
        if not fp.is_file() or fp.stat().st_size == 0:
            continue
        if rel.endswith(".json"):
            try:
                json.loads(fp.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError) as exc:
                errors.append(f"invalid JSON in {rel}: {exc}")
        elif rel.endswith(".toml"):
            try:
                tomllib.loads(fp.read_text(encoding="utf-8"))
            except (OSError, tomllib.TOMLDecodeError) as exc:
                errors.append(f"invalid TOML in {rel}: {exc}")
        elif rel.endswith(".py"):
            try:
                compile(fp.read_text(encoding="utf-8"), rel, "exec")
            except (OSError, SyntaxError) as exc:
                errors.append(f"Python syntax error in {rel}: {exc}")
    return errors


def verify_core_license_headers() -> list[str]:
    errors: list[str] = []
    for rel in CORE_HEADER_GUARD_PATHS:
        fp = ROOT / rel
        if not fp.is_file() or fp.stat().st_size == 0:
            continue
        head = fp.read_text(encoding="utf-8", errors="replace")[:512]
        if "Voxion Labs" not in head or "VL-MPL" not in head:
            errors.append(f"missing VL-MPL header notice in {rel}")
    return errors


def run_optional_tests(build_dir: Path) -> list[str]:
    errors: list[str] = []
    ctest_file = build_dir / "CTestTestfile.cmake"
    if ctest_file.is_file():
        rc = subprocess.call(
            ["ctest", "--test-dir", str(build_dir), "--output-on-failure"]
        )
        if rc != 0:
            errors.append(f"ctest failed with exit code {rc}")

    pyproject = ROOT / "pyproject.toml"
    if (
        pyproject.is_file()
        and pyproject.stat().st_size > 0
        and importlib.util.find_spec("pytest") is not None
    ):
        rc = subprocess.call(
            [sys.executable, "-m", "pytest", "tests/python", "-q"],
            cwd=ROOT,
        )
        if rc != 0:
            errors.append(f"pytest failed with exit code {rc}")
    return errors


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Verify Kshar policy, syntax, license integrity, and optional test suites."
    )
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=ROOT / "build",
        help="CMake build directory for optional CTest execution.",
    )
    parser.add_argument(
        "--run-tests",
        action="store_true",
        help="Run CTest and pytest if build artifacts and test dependencies exist.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if not POLICY_PATH.is_file():
        print(f"ERROR: Missing policy file at {POLICY_PATH}", file=sys.stderr)
        return 1

    policy = json.loads(POLICY_PATH.read_text(encoding="utf-8"))
    tracked = _git_tracked_files()

    errors: list[str] = []
    errors.extend(verify_license(policy))
    errors.extend(verify_zero_forbidden(tracked, policy))
    errors.extend(verify_structured_configs(tracked))
    errors.extend(verify_core_license_headers())
    if args.run_tests:
        errors.extend(run_optional_tests(args.build_dir))

    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        return 1

    populated = sum(
        1
        for rel in tracked
        if (ROOT / rel).is_file() and (ROOT / rel).stat().st_size > 0
    )
    print(
        f"[ok] policy, syntax, and integrity verified ({populated}/{len(tracked)} files populated)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
