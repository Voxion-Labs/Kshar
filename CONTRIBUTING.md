# Contributing to Kshar

**Important Legal Notice:** **Kshar** is proprietary software owned exclusively by
**Voxion Labs** and **Rudranarayan Jena** under the **Voxion Labs Master Proprietary
License (VL-MPL) Version 2.1** (see `LICENSE`). This repository is **not** open-source.
Visibility is provided solely for academic peer-review, security auditing, local
offline evaluation, and authorized architectural optimizations under Section 2 and
Section 4 of `LICENSE`.

## 1. Intellectual Property Assignment (VL-MPL v2.1 Section 4)

By submitting any pull request, patch, benchmark improvement, bug fix, or documentation
update to this repository, you confirm and agree under Section 4 of `LICENSE` that:

1. All copyrights and intellectual property rights in the submission are irrevocably and
   perpetually transferred to **Voxion Labs**.
2. Submissions must contain original work free from conflicting third-party obligations or
   incompatible copyleft code.
3. No automated AI training ingestion or unauthorized derivative redistribution is
   permitted (`LICENSE` Sections 3, 4.1, and 4.2).

Every pull request must complete the checklist in `.github/PULL_REQUEST_TEMPLATE.md`.

## 2. Hard Architecture & Policy Invariants

All changes are automatically audited by `scripts/check_all.py` and `voxion-bot`
(`.github/voxion-bot/policy.json`). Submissions violating any invariant below will be
rejected:

- **Zero Forbidden Toolchains:** Zero JavaScript, TypeScript, Node.js, React,
  `node_modules`, or Rust anywhere in the tree. Web report outputs (`kshar/frontend/report_web/`)
  must remain strictly static Zero-JS HTML5/CSS/SVG (`0` `<script>` tags).
- **License & Header Integrity:** `LICENSE` canonical LF SHA-256 must match
  `.github/voxion-bot/policy.json`. All new `.hpp`, `.h`, `.cpp`, and `.py` source files
  must retain the standard two-line VL-MPL v2.1 copyright notice.
- **Determinism:** Fault injection (`core/src/fault/`), PRNG substreams (`DeterministicRng`),
  and campaign summaries must remain seed-reproducible across platforms and thread counts.
- **Safety Isolation:** Local API endpoints (`kshar/api/server.py`) must remain bound to
  loopback (`127.0.0.1`) by default, and long-running stress kernels must honor `Watchdog`
  cancellation (`wall_timeout_ms`, `max_rss_bytes`, `max_temp_celsius`).

## 3. Coding Standards & Tooling Gates

### C++20 Core (`core/`, `apps/`, `tests/cpp/`, `tests/fuzz/`, `benchmarks/`)
- Standard: ISO C++20 with exceptions/warnings promoted to errors under CI
  (`KSHAR_WERROR=ON`, `-Wall -Wextra -Wpedantic -Werror` on GCC/Clang; `/W4 /WX` on MSVC).
- Formatting & Static Analysis: Follow `.clang-format` (100-column limit, 4-space indent)
  and `.clang-tidy` (`WarningsAsErrors: '*'`).
- Public C++ headers (`core/include/kshar/*.hpp`) and the versioned C ABI (`kshar_c_api.h`,
  `plugin_abi.hpp`) are protected paths requiring maintainer approval.

### Python SDK, Frontend & Tooling (`kshar/`, `tests/`, `examples/`, `scripts/`, `plugins/`)
- Compatibility: Python >= 3.11 (`from __future__ import annotations`).
- Linting & Formatting: Must pass `ruff check` (`E, F, I, UP, B, SIM, RUF`) and
  `ruff format --check` at a 100-character line limit.
- Type Checking: Must pass `mypy --strict` cleanly.
- Schema & Template Integrity: Tracked `.json` schemas/configs and HTML/CSS templates must
  validate without syntax or XSS escaping regressions.

## 4. Verification Before Opening a Pull Request

1. **Repository Policy & Integrity:**
   ```bash
   python scripts/check_all.py
   ```
2. **Native C++20 Build & CTest Suite (with Benchmarks & Tests):**
   ```bash
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKSHAR_WERROR=ON -DKSHAR_BUILD_TESTS=ON -DKSHAR_BUILD_BENCHMARKS=ON
   cmake --build build --config Release --parallel
   ctest --test-dir build --output-on-failure --parallel
   ```
3. **Python Extension (`nanobind`) & Test Suite:**
   ```bash
   pip install --no-build-isolation -e ".[dev]"
   ruff check kshar tests examples scripts plugins
   ruff format --check kshar tests examples scripts plugins
   mypy kshar tests examples scripts
   pytest tests/python tests/integration
   ```
4. **Sanitizers & Benchmarks (Linux/POSIX):**
   Verify ASan/UBSan and TSan CTest builds (`KSHAR_ENABLE_ASAN`, `KSHAR_ENABLE_UBSAN`,
   `KSHAR_ENABLE_TSAN`) and confirm no numerical or latency regressions via
   `scripts/pr_benchmark.py`.

## 5. Protected Paths & Review Routing

Modifications touching `LICENSE`, `SECURITY.md`, `Makefile`, `CMakeLists.txt`,
`pyproject.toml`, `VERSION`, `.github/`, `core/include/kshar/`, `schemas/`, or `scripts/`
require explicit review and sign-off from `@R-Jena` per `.github/CODEOWNERS`.
