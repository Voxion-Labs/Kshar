# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Tests for release metadata, CycloneDX/SPDX SBOMs, and SHA-256 provenance verification."""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ATTEST_SCRIPT = ROOT / "scripts" / "release_attest.py"


def test_release_metadata_version_and_citation_parity() -> None:
    """Verify VERSION, CHANGELOG.md, and CITATION.cff align cleanly."""
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    changelog = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    citation = (ROOT / "CITATION.cff").read_text(encoding="utf-8")

    assert version
    assert f"[{version}]" in changelog
    assert "cff-version: 1.2.0" in citation
    assert f'version: "{version}"' in citation
    assert "VL-MPL" in changelog


def test_release_attest_roundtrip_and_tamper_detection(tmp_path: Path) -> None:
    """Generate and verify SBOMs and checksums for wheels, CLI binaries, and headers."""
    assets_dir = tmp_path / "assets"
    (assets_dir / "wheels").mkdir(parents=True)
    (assets_dir / "cli" / "bin").mkdir(parents=True)
    (assets_dir / "cli" / "include" / "kshar").mkdir(parents=True)

    wheel_file = assets_dir / "wheels" / "kshar-0.1.0-cp312-cp312-linux_x86_64.whl"
    cli_file = assets_dir / "cli" / "bin" / "kshar-cli"
    hdr_file = assets_dir / "cli" / "include" / "kshar" / "kshar.hpp"

    wheel_file.write_bytes(b"wheel-payload-01")
    cli_file.write_bytes(b"cli-binary-payload-02")
    hdr_file.write_text("#pragma once\n", encoding="utf-8")

    out_dir = assets_dir / "attestations"
    gen_proc = subprocess.run(
        [
            sys.executable,
            str(ATTEST_SCRIPT),
            "generate",
            "--assets-dir",
            str(assets_dir),
            "--out-dir",
            str(out_dir),
            "--repo-root",
            str(ROOT),
            "--version",
            "0.1.0",
            "--commit",
            "a" * 40,
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    assert gen_proc.returncode == 0, gen_proc.stderr

    ver_proc = subprocess.run(
        [
            sys.executable,
            str(ATTEST_SCRIPT),
            "verify",
            "--assets-dir",
            str(assets_dir),
            "--attestations-dir",
            str(out_dir),
            "--version",
            "0.1.0",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    assert ver_proc.returncode == 0, ver_proc.stderr

    checksum_doc = json.loads((out_dir / "kshar-0.1.0-checksums.json").read_text(encoding="utf-8"))
    assert checksum_doc["category_counts"]["wheel"] == 1
    assert checksum_doc["category_counts"]["kshar-cli"] == 1
    assert checksum_doc["category_counts"]["header"] == 1

    cdx_doc = json.loads((out_dir / "kshar-0.1.0.cdx.json").read_text(encoding="utf-8"))
    assert cdx_doc["bomFormat"] == "CycloneDX"
    assert cdx_doc["specVersion"] == "1.5"
    assert len(cdx_doc["components"]) >= 8

    spdx_doc = json.loads((out_dir / "kshar-0.1.0.spdx.json").read_text(encoding="utf-8"))
    assert spdx_doc["spdxVersion"] == "SPDX-2.3"
    assert len(spdx_doc["packages"]) >= 9

    cli_file.write_bytes(b"tampered-binary")
    tamper_proc = subprocess.run(
        [
            sys.executable,
            str(ATTEST_SCRIPT),
            "verify",
            "--assets-dir",
            str(assets_dir),
            "--attestations-dir",
            str(out_dir),
            "--version",
            "0.1.0",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    assert tamper_proc.returncode != 0
    assert "SHA-256 mismatch" in tamper_proc.stderr
