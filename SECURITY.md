# Security Policy

## Scope and Intended Behavior

Kshar is an experimental local research and benchmarking tool distributed
strictly "AS IS" under the Voxion Labs Master Proprietary License (VL-MPL)
Version 2.1.

The following behaviors are **core intended features** of Kshar and are
**not security vulnerabilities**:

- Intentional IEEE-754 bit-level fault injection (sign, exponent, and mantissa
  bit manipulation) into target host memory buffers.
- Controlled zero-copy tensor perturbation, stuck-at bit emulation, burst
  corruption, precision decay, and synthetic numerical anomalies (NaN, Inf,
  subnormal injection).
- High-intensity CPU, cache-line, lock-contention, SIMD, TLB, and host-RAM
  bandwidth stress kernels that intentionally degrade latency or throughput
  during experiments.
- Watchdog-triggered process aborts or sandbox catches caused by configured
  fault campaigns exceeding memory, wall-clock, or thermal thresholds.

## In-Scope Security Vulnerabilities

Reports are accepted for unintended defects that break isolation, parsing
safety, or supply-chain boundaries, including:

- Out-of-bounds memory corruption or arbitrary code execution triggered by
  malformed `.ksharbin` trace files (`core/src/telemetry/trace_reader.cpp`) or
  malformed native plugin binaries/metadata (`core/src/plugins/validator.cpp`).
- Unintended sandbox escape or host-file/network access outside configured
  experiment targets.
- Binding or exposure of the local telemetry API (`kshar/api/server.py`) beyond
  `127.0.0.1` / loopback by default.
- CI/CD workflow privilege escalation or untrusted fork-PR execution vectors.

## Supported Versions

| Version | Status |
| --- | --- |
| `0.1.x` / `main` | Active development |

## Reporting a Vulnerability

Do not open public GitHub issues for in-scope security vulnerabilities.

1. Use GitHub Private Vulnerability Reporting ("Security" -> "Advisories" ->
   "Report a vulnerability") on `Voxion-Labs/Kshar`.
2. Include the commit SHA, OS/architecture, minimal reproduction input or trace,
   and observed failure mode.

Maintainers will acknowledge valid reports and coordinate fixes in accordance
with VL-MPL v2.1 governance.
