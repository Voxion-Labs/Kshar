# Changelog

All notable changes to **Kshar** are documented in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project
adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- Release provenance, SHA-256 checksum manifests (`SHA256SUMS.txt`, JSON catalog), and
  CycloneDX 1.5 + SPDX 2.3 SBOM generation and verification (`scripts/release_attest.py`).
- Academic citation metadata (`CITATION.cff`) aligned with `VERSION`.

## [0.1.0] - 2027-01-01

### Added
- **C++20 Core Engine (`kshar_core`)**
  - Deterministic PRNG (`SplitMix64` and keyed `Philox-4x32-10` substreams) and strided
    `TensorView` validation (`float64`, `float32`, `float16`, `bfloat16`, `float8_e4m3`,
    `float8_e5m2`, `int32`, `int16`, `int8`, `uint8`).
  - Hardware-realistic fault-injection engines: bit-flip (`Any`, `Sign`, `Exponent`, `Mantissa`,
    `ExponentMsb`, `MantissaMsb`, `ExplicitBit`), stuck-at-0 / stuck-at-1 cell models, multi-bit
    spatial bursts, subnormal & precision decay, and synthetic NaN/Inf/sign-flip anomaly sweeps.
  - Cross-platform hardware abstraction layer (`kshar::hal`) covering Linux, Windows, and macOS
    CPU topology probes, process RSS telemetry, monotonic nanosecond timers, thread affinity,
    and thermal sensor reads.
  - Safety watchdog (`Watchdog` / `ScopedWatchdog`) enforcing wall-clock timeout, RSS ceilings,
    and thermal abort preemption across stress kernels and fault campaigns.
  - Stress kernels (`SIMD` throughput, `STREAM` memory bandwidth, false sharing, mutex/atomic
    lock contention, and thermal ramp) with cancellation responsiveness.
  - Lock-free `TelemetryRingBuffer`, thread-safe `HdrHistogram`, binary `.kshtrace` v1
    writer/reader with CRC32C verification, and chunked IPC stream encoder/decoder.
  - Versioned C ABI (`kshar_c_api.h`) and dynamic native plugin ABI (`plugin_abi.hpp`) with
    descriptor validator and registry lifecycle management.
- **Native CLI (`kshar-cli`)**
  - Full command suite (`probe`, `fault`, `stress`, `inspect`, `plugin`, `diff`, `doctor`,
    `completion`, `version`) with JSON and compact tabular outputs.
- **Python SDK & ML Resilience Bridge (`kshar`)**
  - `nanobind` zero-copy C++20 extension bridge (`kshar._core`) with NumPy & DLPack buffer
    adaptation and custom Python plugin registration (`KsharPythonPlugin`).
  - Experiment campaign orchestration (`CampaignEngine`), `SensitivityProfiler`,
    `FaultDiffAnalyzer`, and optional `TorchModelAdapter` / `OnnxModelAdapter` integrations.
  - CSV, Prometheus, HDF5, and Parquet telemetry exporters plus Zero-JS dark-studio
    HTML5/CSS/SVG report builder and pure-Python ANSI/Unicode TUI dashboard and inspector.
- **Verification, Benchmarks & Automation**
  - C++20 CTest suite covering bitmask determinism, strided guards, watchdog isolation, C-ABI
    matrix parity, and IPC/plugin fuzz boundaries, alongside LibFuzzer harnesses and ASan/UBSan/TSan
    and Clang-Tidy verification gates.
  - Native C++20 microbenchmarks (`kshar_bench_*`) and PR benchmark/numerical-drift regression
    gating.
- **Licensing**
  - Governed by the Voxion Labs Master Proprietary License (VL-MPL) v2.1 (`LICENSE`).
