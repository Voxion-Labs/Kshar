# Project Governance

**Kshar** is a proprietary research and resilience engineering system owned and governed
exclusively by **Voxion Labs** under the **Voxion Labs Master Proprietary License
(VL-MPL) Version 2.1** (`LICENSE`).

## 1. Governance Model & Final Authority

Kshar operates under a **single-maintainer proprietary governance model**:

- **Founder & Lead Maintainer:** **Rudranarayan Jena** (`@R-Jena`, Voxion Labs) holds sole
  architectural authority, intellectual property ownership, release signing authority, and
  final decision rights over all code, specifications, roadmaps, and licensing decisions.
- **Maintainer Sign-Off (`.github/CODEOWNERS`):** Every change across core headers, build
  toolchains, schemas, scripts, security policy, and automation requires explicit review
  from `@R-Jena`.
- **No Unilateral Merge Rights:** Community or external collaborators do not receive write
  access or merge permissions on protected branches (`main`).

## 2. Repository Integrity & Protected Paths

Automated integrity controls in `.github/voxion-bot/policy.json` and
`.github/workflows/voxion_bot.yml` enforce strict boundaries on every push to `main`:

- **Protected Paths:**
  - Licensing & legal: `LICENSE`, `NOTICE`, `SECURITY.md`, `CONTRIBUTING.md`,
    `GOVERNANCE.md`, `CITATION.cff`
  - Build & packaging contracts: `CMakeLists.txt`, `pyproject.toml`, `Makefile`, `VERSION`
  - Public ABI & schema contracts: `core/include/kshar/`, `schemas/`, `scripts/`
  - Automation & provenance: `.github/CODEOWNERS`, `.github/workflows/`,
    `.github/voxion-bot.manifest.json`, `.github/voxion-bot/`
- **Immutable Provenance Ledger:** For every non-ledger commit on `main`, `voxion-bot`
  computes per-file SHA-256 hashes, C++20/Python completion metrics, and `LICENSE` LF
  digest verification, publishing signed-style audit state to `.github/voxion-bot/ledger.json`
  and `.github/voxion-bot/repo_manifest.json`.
- **Supply-Chain Hardening:**
  - `pull_request_target` triggers are explicitly prohibited (`reject_pull_request_target: true`).
  - Fork pull requests execute strictly with `contents: read` and zero secret exposure
    (`reject_fork_secrets: true`).
  - Zero JavaScript, TypeScript, Node.js, React, `node_modules`, or Rust policy is
    continuously enforced on every commit.

## 3. Versioning, ABI & Trace Stability Policy

Kshar adheres to Semantic Versioning tracked in `VERSION` and documented in `CHANGELOG.md`:

- **C ABI (`core/include/kshar/kshar_c_api.h`):** `KSHAR_C_API_VERSION` and exported C
  struct layouts remain backwards-compatible across minor releases within `0.x` or any
  future major series; breaking ABI changes increment the major ABI version and update
  compatibility parity tests (`tests/integration/test_c_api_abi_compat.py`).
- **Native Plugin ABI (`core/include/kshar/plugin_abi.hpp`):** Verified via
  `kPluginAbiMagic`, `kPluginAbiMajor`, `kPluginAbiMinor`, `sizeof(PluginDescriptor)`,
  and wire-serialization bounds validators.
- **Binary Telemetry & Schemas (`schemas/`):** `.kshtrace` binary trace headers and JSON
  campaign/benchmark schemas (`schemas/*.schema.json`) carry explicit version identifiers
  and must preserve deterministic round-trip parsing.

## 4. Release Management & Cryptographic Attestations

Tagged releases (`v*.*.*`) are governed by `.github/workflows/release.yml` and
`scripts/release_attest.py`:

1. **Tag Parity:** Release tags must match `VERSION`, `CHANGELOG.md`, and `CITATION.cff`,
   and pass full `LICENSE` SHA-256 verification.
2. **Release Artifacts:** Multi-platform native bundles (`kshar-cli`, C/C++ headers,
   `kshar_core`, CMake package configs, `LICENSE`, `NOTICE`) and Python wheels (`cp311`,
   `cp312`).
3. **SBOM & Checksum Attestations:** Every draft release generates and cryptographically
   verifies `SHA256SUMS.txt`, `kshar-<version>-checksums.json`, CycloneDX 1.5
   (`kshar-<version>.cdx.json`), SPDX 2.3 (`kshar-<version>.spdx.json`), and SLSA/in-toto
   provenance statements (`kshar-<version>.provenance.json`).

## 5. Security & Licensing Enforcement

- **Security Vulnerabilities:** Reported privately per `SECURITY.md` rather than public
  issue trackers. Intentional fault-injection, stress, and watchdog preemption mechanisms
  are core product behavior, not security bugs.
- **Compliance & IP Violations:** Unauthorized commercial exploitation, derivative forks,
  public SaaS hosting, or automated AI model ingestion are governed by `LICENSE`
  Sections 3–5 and enforced solely by **Voxion Labs**.
