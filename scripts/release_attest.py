#!/usr/bin/env python3
# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Generate and verify release SHA-256 checksums, CycloneDX 1.5 SBOM, and SPDX 2.3 SBOM."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import TypedDict

NAMESPACE_KSHAR = uuid.UUID("7f3c9b14-2c18-4d4a-9e85-6a4b3f108c21")


class AssetRecord(TypedDict):
    """Metadata record describing one release artifact."""

    path: str
    name: str
    category: str
    size_bytes: int
    sha256: str


def _sha256_file(path: Path, normalize_lf: bool = False) -> str:
    raw = path.read_bytes()
    if normalize_lf:
        raw = raw.replace(b"\r\n", b"\n")
    return hashlib.sha256(raw).hexdigest()


def _classify_asset(rel_posix: str) -> str:
    lower = rel_posix.lower()
    name = Path(rel_posix).name.lower()
    if lower.endswith(".whl"):
        return "wheel"
    if lower.endswith(".tar.gz") or lower.endswith(".zip"):
        return "archive"
    if name in {"kshar-cli", "kshar-cli.exe"} or "/bin/kshar" in lower:
        return "kshar-cli"
    if lower.endswith((".h", ".hpp")):
        return "header"
    if lower.endswith((".so", ".dylib", ".dll", ".a", ".lib", ".cmake")) or ".so." in name:
        return "library"
    if name in {"license", "notice"}:
        return "license"
    return "other"


def collect_assets(assets_dir: Path, exclude_dirs: set[Path] | None = None) -> list[AssetRecord]:
    """Walk ``assets_dir`` and return sorted deterministic asset records."""
    resolved_excludes = {p.resolve() for p in (exclude_dirs or set())}
    records: list[AssetRecord] = []
    for fp in sorted(assets_dir.rglob("*")):
        if not fp.is_file():
            continue
        resolved = fp.resolve()
        if any(ex in resolved.parents or ex == resolved for ex in resolved_excludes):
            continue
        rel = fp.relative_to(assets_dir).as_posix()
        records.append(
            AssetRecord(
                path=rel,
                name=fp.name,
                category=_classify_asset(rel),
                size_bytes=fp.stat().st_size,
                sha256=_sha256_file(fp),
            )
        )
    records.sort(key=lambda r: r["path"])
    return records


def _declared_upstream_components() -> list[dict[str, str]]:
    return [
        {
            "name": "nanobind",
            "version": "2.2.0",
            "license": "BSD-3-Clause",
            "purl": "pkg:pypi/nanobind@2.2.0",
            "scope": "build-and-runtime",
        },
        {
            "name": "scikit-build-core",
            "version": "0.10.0",
            "license": "Apache-2.0",
            "purl": "pkg:pypi/scikit-build-core@0.10.0",
            "scope": "build",
        },
        {
            "name": "numpy",
            "version": "1.26.0",
            "license": "BSD-3-Clause",
            "purl": "pkg:pypi/numpy@1.26.0",
            "scope": "required",
        },
        {
            "name": "torch",
            "version": "2.2.0",
            "license": "BSD-3-Clause",
            "purl": "pkg:pypi/torch@2.2.0",
            "scope": "optional",
        },
        {
            "name": "onnxruntime",
            "version": "1.17.0",
            "license": "MIT",
            "purl": "pkg:pypi/onnxruntime@1.17.0",
            "scope": "optional",
        },
    ]


def build_cyclonedx_sbom(
    version: str,
    commit_sha: str,
    timestamp_utc: str,
    assets: list[AssetRecord],
    license_sha256: str,
) -> dict[str, object]:
    """Construct a CycloneDX 1.5 JSON document for Kshar and its release artifacts."""
    serial = f"urn:uuid:{uuid.uuid5(NAMESPACE_KSHAR, f'cdx:{version}:{commit_sha}')}"
    components: list[dict[str, object]] = []

    for asset in assets:
        comp_type = "application" if asset["category"] == "kshar-cli" else "library"
        if asset["category"] in {"header", "license", "other"}:
            comp_type = "file"
        components.append(
            {
                "type": comp_type,
                "bom-ref": f"asset:{asset['path']}",
                "name": asset["name"],
                "version": version,
                "description": f"Kshar release {asset['category']} artifact ({asset['path']})",
                "hashes": [{"alg": "SHA-256", "content": asset["sha256"]}],
                "licenses": [{"license": {"name": "VL-MPL-2.1"}}],
                "properties": [
                    {"name": "kshar:category", "value": asset["category"]},
                    {"name": "kshar:path", "value": asset["path"]},
                    {"name": "kshar:size_bytes", "value": str(asset["size_bytes"])},
                ],
            }
        )

    for dep in _declared_upstream_components():
        components.append(
            {
                "type": "library",
                "bom-ref": dep["purl"],
                "name": dep["name"],
                "version": dep["version"],
                "purl": dep["purl"],
                "scope": "optional" if dep["scope"] == "optional" else "required",
                "licenses": [{"license": {"id": dep["license"]}}],
            }
        )

    return {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "serialNumber": serial,
        "version": 1,
        "metadata": {
            "timestamp": timestamp_utc,
            "tools": [
                {
                    "vendor": "Voxion Labs",
                    "name": "kshar-release-attest",
                    "version": version,
                }
            ],
            "component": {
                "type": "application",
                "bom-ref": f"pkg:generic/kshar@{version}",
                "name": "kshar",
                "version": version,
                "supplier": {"name": "Voxion Labs"},
                "licenses": [{"license": {"name": "VL-MPL-2.1"}}],
                "properties": [
                    {"name": "kshar:commit_sha", "value": commit_sha},
                    {"name": "kshar:license_lf_sha256", "value": license_sha256},
                ],
            },
        },
        "components": components,
    }


def build_spdx_sbom(
    version: str,
    commit_sha: str,
    timestamp_utc: str,
    assets: list[AssetRecord],
) -> dict[str, object]:
    """Construct an SPDX 2.3 JSON document describing Kshar packages and assets."""
    doc_ns = f"https://voxionlabs.example/spdx/kshar/{version}/{commit_sha[:12]}"
    packages: list[dict[str, object]] = [
        {
            "SPDXID": "SPDXRef-Package-kshar",
            "name": "kshar",
            "versionInfo": version,
            "downloadLocation": "https://github.com/Voxion-Labs/Kshar",
            "filesAnalyzed": False,
            "supplier": "Organization: Voxion Labs",
            "licenseConcluded": "LicenseRef-VL-MPL-2.1",
            "licenseDeclared": "LicenseRef-VL-MPL-2.1",
            "copyrightText": "Copyright (c) 2026 Voxion Labs & Rudranarayan Jena",
        }
    ]
    relationships: list[dict[str, str]] = [
        {
            "spdxElementId": "SPDXRef-DOCUMENT",
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": "SPDXRef-Package-kshar",
        }
    ]

    for idx, asset in enumerate(assets):
        spdx_id = f"SPDXRef-Asset-{idx}"
        packages.append(
            {
                "SPDXID": spdx_id,
                "name": asset["path"],
                "versionInfo": version,
                "downloadLocation": "NOASSERTION",
                "filesAnalyzed": False,
                "licenseConcluded": "LicenseRef-VL-MPL-2.1",
                "licenseDeclared": "LicenseRef-VL-MPL-2.1",
                "checksums": [{"algorithm": "SHA256", "checksumValue": asset["sha256"]}],
                "comment": f"category={asset['category']};size_bytes={asset['size_bytes']}",
            }
        )
        relationships.append(
            {
                "spdxElementId": "SPDXRef-Package-kshar",
                "relationshipType": "CONTAINS",
                "relatedSpdxElement": spdx_id,
            }
        )

    for dep in _declared_upstream_components():
        safe_name = dep["name"].replace("-", "_")
        spdx_id = f"SPDXRef-Dep-{safe_name}"
        packages.append(
            {
                "SPDXID": spdx_id,
                "name": dep["name"],
                "versionInfo": dep["version"],
                "downloadLocation": "https://pypi.org/project/" + dep["name"] + "/",
                "filesAnalyzed": False,
                "licenseConcluded": dep["license"],
                "licenseDeclared": dep["license"],
                "externalRefs": [
                    {
                        "referenceCategory": "PACKAGE-MANAGER",
                        "referenceType": "purl",
                        "referenceLocator": dep["purl"],
                    }
                ],
            }
        )
        relationships.append(
            {
                "spdxElementId": "SPDXRef-Package-kshar",
                "relationshipType": "DEPENDS_ON",
                "relatedSpdxElement": spdx_id,
            }
        )

    return {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"kshar-{version}",
        "documentNamespace": doc_ns,
        "creationInfo": {
            "created": timestamp_utc,
            "creators": [
                "Organization: Voxion Labs",
                f"Tool: kshar-release-attest-{version}",
            ],
        },
        "packages": packages,
        "relationships": relationships,
    }


def generate_release_attestations(
    assets_dir: Path,
    out_dir: Path,
    repo_root: Path,
    version: str,
    commit_sha: str,
) -> dict[str, Path]:
    """Generate SHA-256 manifests, provenance JSON, CycloneDX 1.5, and SPDX 2.3 SBOMs."""
    out_dir.mkdir(parents=True, exist_ok=True)
    license_file = repo_root / "LICENSE"
    if not license_file.is_file():
        raise FileNotFoundError(f"Missing LICENSE at {license_file}")
    license_sha = _sha256_file(license_file, normalize_lf=True)

    timestamp_utc = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    assets = collect_assets(assets_dir, exclude_dirs={out_dir})
    if not assets:
        raise ValueError(f"No release assets found under {assets_dir}")

    category_counts: dict[str, int] = {}
    for asset in assets:
        cat = asset["category"]
        category_counts[cat] = category_counts.get(cat, 0) + 1

    sums_lines = [f"{asset['sha256']}  {asset['path']}" for asset in assets]
    sums_path = out_dir / "SHA256SUMS.txt"
    sums_path.write_text("\n".join(sums_lines) + "\n", encoding="utf-8")

    checksum_doc = {
        "schema_version": "1.0.0",
        "project": "Kshar",
        "version": version,
        "commit_sha": commit_sha,
        "generated_utc": timestamp_utc,
        "license_lf_sha256": license_sha,
        "total_assets": len(assets),
        "category_counts": dict(sorted(category_counts.items())),
        "assets": assets,
    }
    checksum_path = out_dir / f"kshar-{version}-checksums.json"
    checksum_path.write_text(json.dumps(checksum_doc, indent=2) + "\n", encoding="utf-8")

    cdx_doc = build_cyclonedx_sbom(version, commit_sha, timestamp_utc, assets, license_sha)
    cdx_path = out_dir / f"kshar-{version}.cdx.json"
    cdx_path.write_text(json.dumps(cdx_doc, indent=2) + "\n", encoding="utf-8")

    spdx_doc = build_spdx_sbom(version, commit_sha, timestamp_utc, assets)
    spdx_path = out_dir / f"kshar-{version}.spdx.json"
    spdx_path.write_text(json.dumps(spdx_doc, indent=2) + "\n", encoding="utf-8")

    provenance_doc = {
        "_type": "https://in-toto.io/Statement/v1",
        "subject": [
            {
                "name": asset["path"],
                "digest": {"sha256": asset["sha256"]},
                "category": asset["category"],
            }
            for asset in assets
        ],
        "predicateType": "https://slsa.dev/provenance/v1",
        "predicate": {
            "buildDefinition": {
                "buildType": "https://voxionlabs.example/kshar/release-build/v1",
                "externalParameters": {
                    "version": version,
                    "source_commit": commit_sha,
                    "license_sha256": license_sha,
                },
            },
            "runDetails": {
                "metadata": {
                    "startedOn": timestamp_utc,
                    "invocationId": f"kshar-{version}-{commit_sha[:12]}",
                },
                "byproducts": [
                    checksum_path.name,
                    cdx_path.name,
                    spdx_path.name,
                    sums_path.name,
                ],
            },
        },
    }
    provenance_path = out_dir / f"kshar-{version}.provenance.json"
    provenance_path.write_text(json.dumps(provenance_doc, indent=2) + "\n", encoding="utf-8")

    return {
        "sha256sums": sums_path,
        "checksums_json": checksum_path,
        "cyclonedx": cdx_path,
        "spdx": spdx_path,
        "provenance": provenance_path,
    }


def verify_release_attestations(assets_dir: Path, attestations_dir: Path, version: str) -> None:
    """Verify SHA256SUMS.txt, checksum catalog, CycloneDX 1.5, SPDX 2.3, and provenance."""
    sums_path = attestations_dir / "SHA256SUMS.txt"
    checksum_path = attestations_dir / f"kshar-{version}-checksums.json"
    cdx_path = attestations_dir / f"kshar-{version}.cdx.json"
    spdx_path = attestations_dir / f"kshar-{version}.spdx.json"
    prov_path = attestations_dir / f"kshar-{version}.provenance.json"

    for req_file in (sums_path, checksum_path, cdx_path, spdx_path, prov_path):
        if not req_file.is_file():
            raise FileNotFoundError(f"Missing release attestation file: {req_file}")

    sums_map: dict[str, str] = {}
    for line in sums_path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        digest, rel_path = line.split("  ", maxsplit=1)
        target = assets_dir / rel_path
        if not target.is_file():
            raise FileNotFoundError(f"Attested asset missing: {target}")
        actual = _sha256_file(target)
        if actual != digest:
            raise ValueError(f"SHA-256 mismatch for {rel_path}: {actual} != {digest}")
        sums_map[rel_path] = digest

    checksum_doc = json.loads(checksum_path.read_text(encoding="utf-8"))
    for entry in checksum_doc.get("assets", []):
        path = str(entry["path"])
        if sums_map.get(path) != str(entry["sha256"]):
            raise ValueError(f"Checksum JSON mismatch for {path}")

    cdx_doc = json.loads(cdx_path.read_text(encoding="utf-8"))
    if cdx_doc.get("bomFormat") != "CycloneDX" or cdx_doc.get("specVersion") != "1.5":
        raise ValueError("Invalid CycloneDX header")

    spdx_doc = json.loads(spdx_path.read_text(encoding="utf-8"))
    if spdx_doc.get("spdxVersion") != "SPDX-2.3":
        raise ValueError("Invalid SPDX version")

    prov_doc = json.loads(prov_path.read_text(encoding="utf-8"))
    subjects = {s["name"]: s["digest"]["sha256"] for s in prov_doc.get("subject", [])}
    if subjects != sums_map:
        raise ValueError("Provenance subjects do not match SHA256SUMS.txt")


def main(argv: list[str] | None = None) -> int:
    """CLI entrypoint for release SBOM and SHA-256 attestation generation/verification."""
    parser = argparse.ArgumentParser(description="Kshar release SBOM and SHA-256 attestor.")
    sub = parser.add_subparsers(dest="command", required=True)

    gen_p = sub.add_parser("generate", help="Generate SBOMs, SHA256SUMS, and provenance.")
    gen_p.add_argument("--assets-dir", type=Path, required=True)
    gen_p.add_argument("--out-dir", type=Path, required=True)
    gen_p.add_argument("--repo-root", type=Path, default=Path("."))
    gen_p.add_argument("--version", required=True)
    gen_p.add_argument("--commit", required=True)

    ver_p = sub.add_parser("verify", help="Verify generated SBOMs and SHA-256 checksums.")
    ver_p.add_argument("--assets-dir", type=Path, required=True)
    ver_p.add_argument("--attestations-dir", type=Path, required=True)
    ver_p.add_argument("--version", required=True)

    args = parser.parse_args(argv)
    if args.command == "generate":
        outputs = generate_release_attestations(
            assets_dir=args.assets_dir,
            out_dir=args.out_dir,
            repo_root=args.repo_root,
            version=args.version,
            commit_sha=args.commit,
        )
        print(f"[ok] generated {len(outputs)} release attestation artifacts for v{args.version}")
        return 0

    verify_release_attestations(
        assets_dir=args.assets_dir,
        attestations_dir=args.attestations_dir,
        version=args.version,
    )
    print(
        f"[ok] verified SHA-256 checksums, CycloneDX 1.5, SPDX 2.3, and provenance v{args.version}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
