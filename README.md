<div align="center">
  <img src="docs/assets/kshar_logo.jpg" alt="Kshar" width="130" />
  <h1>Kshar</h1>
  <p>Cross-Platform ML Numerical Resilience, Silent Data Corruption, and Hardware-Stress Runtime</p>
  <p>
    <a href="#overview">Overview</a> |
    <a href="#architecture">Architecture</a> |
    <a href="#capabilities">Capabilities</a> |
    <a href="#build-and-installation">Build</a> |
    <a href="#cli-reference">CLI</a> |
    <a href="#verification">Verification</a> |
    <a href="CONTRIBUTING.md">Contributing</a> |
    <a href="GOVERNANCE.md">Governance</a> |
    <a href="LICENSE">License (VL-MPL v2.1)</a>
  </p>
</div>

---

## Overview

**Kshar** (`0.1.0`) is a proprietary C++20 bare-metal execution engine and Python/nanobind experimentation system built to measure silent data corruption (SDC), bit-level hardware fault sensitivity, numerical precision decay, and host resource contention across ML tensors, inference runtimes, and native libraries.

Core execution paths—IEEE-754/integer memory perturbation, PRNG substream generation, hardware topology probes, thread-safe latency histograms, watchdog preemption, and memory/SIMD stress kernels—execute inside `kshar_core` (ISO C++20). Python orchestration adapters (`kshar.*`) interface with `kshar_core` through zero-copy PyBuffer and DLPack bindings (`kshar._core`), backed by a versioned C ABI (`kshar_c_api.h`) and native dynamic plugin ABI (`plugin_abi.hpp`).

Repository policy strictly prohibits JavaScript, TypeScript, Node.js, and Rust across all subsystems (`scripts/check_all.py`, `.github/voxion-bot/policy.json`). Terminal inspection and static HTML5/CSS/SVG report generation are implemented in pure Python with zero client-side scripting (`<script>` tags = `0`).

---

## Architecture

### Layered Execution Topology

```text
+-----------------------------------------------------------------------------------+
|                               User & Automation Layer                             |
|                                                                                   |
|   kshar (Python CLI)     kshar-cli (Native C++20 CLI)     kshar.api (127.0.0.1)   |
|   kshar.frontend (Pure-Python TUI + Static Zero-JS HTML5/CSS/SVG Report Builder)  |
+-----------------------------------------+-----------------------------------------+
                                          |
                                          v
+-----------------------------------------------------------------------------------+
|                       Python Experimentation & ML Bridge (kshar/)                 |
|                                                                                   |
|   campaigns/             ml/                           analytics/                 |
|   - CampaignEngine       - Numpy / DLPack Adapters     - FaultDiffAnalyzer        |
|   - MonteCarloRunner     - TorchModelAdapter (opt.)    - Sensitivity & Roofline   |
|   - TOML Profile Loader  - OnnxModelAdapter (opt.)     - HdrJitter & Exporters    |
|   - Replay Bundles       - SensitivityProfiler           (CSV, Prom, HDF5, Parq.) |
|                                                                                   |
|   plugins/ (KsharPythonPlugin, manifest validator, CLI scaffolding)               |
+-----------------------------------------+-----------------------------------------+
                                          |
            Zero-Copy PyBuffer / DLPack   |   Versioned C ABI & Native Plugin ABI
                 (core/bindings/)         |   (kshar_c_api.h / plugin_abi.hpp)
                                          v
+-----------------------------------------------------------------------------------+
|                           C++20 Bare-Metal Runtime (kshar_core)                   |
|                                                                                   |
|  +-----------------------+  +-----------------------+  +-----------------------+  |
|  | fault                 |  | stress                |  | watchdog              |  |
|  | - DeterministicRng    |  | - SimdThroughput      |  | - Wall Timeout        |  |
|  |   (SplitMix64/Philox) |  | - MemoryBandwidth     |  | - Process RSS Cap     |  |
|  | - BitFlip (Any/Sign/  |  | - FalseSharing        |  | - Thermal Abort       |  |
|  |   Exp/Mant/Explicit)  |  | - LockContention      |  | - ScopedWatchdog      |  |
|  | - StuckAtZero / One   |  | - ThermalRamp         |  |                       |  |
|  | - Spatial Burst       |  +-----------------------+  +-----------------------+  |
|  | - PrecisionDecay      |                                                        |
|  | - SyntheticAnomalies  |  +-----------------------+  +-----------------------+  |
|  +-----------------------+  | telemetry             |  | hal                   |  |
|                             | - RingBuffer          |  | - CPU Topology Probe  |  |
|                             | - HdrHistogram        |  | - Monotonic Timers    |  |
|                             | - .ksharbin v1 CRC32C |  | - Thread Affinity     |  |
|                             | - IPC Frame Codec     |  | - RSS & Sensor Reads  |  |
|                             +-----------------------+  +-----------------------+  |
+-----------------------------------------------------------------------------------+
```

### Fault-Injection & Watchdog Dataflow

```text
  [Campaign Config / TOML Profile]
                 |
                 v
     +-----------------------+       Timeout / RSS / Thermal Breach
     |  Watchdog Guard       |<-------------------------------------+
     +-----------+-----------+                                      |
                 | Armed                                            |
                 v                                                  |
     +-----------------------+     Keyed Seed (seed, run, layer)    |
     |  TensorView Mutator   |<---------------------------------+   |
     |  (Zero-Copy Strided)  |                                  |   |
     +-----------+-----------+                                  |   |
                 | Mutate in place                              |   |
                 v                                              |   |
     +-----------------------+     Wait / Poll Sensors          |   |
     |  Stress Kernel /      +----------------------------------+---+
     |  Inference Pass       |
     +-----------+-----------+
                 | Latency, Bit-Flip Counts, Drift Metrics
                 v
     +-----------------------+     .ksharbin / JSON / SVG / CSV / Parquet
     |  Telemetry RingBuffer +-------------------------------------------> [Reports / Diff]
     +-----------------------+
```

---

## Capabilities

| Subsystem | Components & Scope | Source Location |
| --- | --- | --- |
| **Fault Injection** | `BitFlip` (`Any`, `Sign`, `Exponent`, `Mantissa`, `ExponentMsb`, `MantissaMsb`, `ExplicitBit`), `StuckAtZero`, `StuckAtOne`, multi-bit `Burst`, `PrecisionDecay` (`Float16`, `BFloat16`, `Float8E4M3`, `Int8` simulation + stochastic/nearest-even rounding), `SyntheticAnomalies` (`NanCascade`, `InfSaturation`, `SubnormalStorm`, `SignFlip`) | [core/src/fault/](core/src/fault/), [core/include/kshar/fault.hpp](core/include/kshar/fault.hpp) |
| **Supported DTypes** | `float64`, `float32`, `float16`, `bfloat16`, `float8_e4m3`, `float8_e5m2`, `int32`, `int16`, `int8`, `uint8` (checked arbitrary strided tensors including negative strides and read-only rejection) | [core/include/kshar/types.hpp](core/include/kshar/types.hpp) |
| **PRNG & Determinism** | `SplitMix64` and keyed counter-based `Philox-4x32-10` substreams (`SeedKey{root_seed, campaign_id, step_id, thread_id}`) with uniform bit-range sampling | [core/src/engine/deterministic_rng.cpp](core/src/engine/deterministic_rng.cpp) |
| **Hardware Stress Kernels** | `SimdThroughput`, `MemoryBandwidth` (`STREAM`-style Triad/Copy), `FalseSharing`, `LockContention`, and `ThermalRamp` with periodic cancellation hooks | [core/src/stress/](core/src/stress/), [core/include/kshar/stress.hpp](core/include/kshar/stress.hpp) |
| **Safety & Isolation** | Asynchronous `Watchdog` & RAII `ScopedWatchdog` monitoring wall-clock timeouts, RSS memory limits, and host thermal thresholds | [core/src/engine/watchdog.cpp](core/src/engine/watchdog.cpp), [core/include/kshar/watchdog.hpp](core/include/kshar/watchdog.hpp) |
| **Cross-Platform HAL** | Linux, Windows, and macOS backends for CPU physical/logical core probing, monotonic clock calibration, CPU affinity, RSS, and thermal telemetry | [core/src/hal/](core/src/hal/), [core/include/kshar/hal.hpp](core/include/kshar/hal.hpp) |
| **Telemetry & Binary Trace** | Lock-free `TelemetryRingBuffer`, concurrent `HdrHistogram`, binary `.ksharbin` v1 trace codec with CRC32C checksums, and chunked `IpcFrameEncoder`/`IpcFrameDecoder` | [core/src/telemetry/](core/src/telemetry/), [schemas/ksharbin_v1.spec.md](schemas/ksharbin_v1.spec.md) |
| **C ABI & Plugin System** | Versioned C ABI (`kshar_c_api.h`) + C++ native dynamic loader (`plugin_abi.hpp`) + Python `KsharPythonPlugin` SDK with manifest validation and scaffolding | [core/include/kshar/kshar_c_api.h](core/include/kshar/kshar_c_api.h), [core/include/kshar/plugin_abi.hpp](core/include/kshar/plugin_abi.hpp), [kshar/plugins/](kshar/plugins/) |
| **ML Sensitivity & Diff** | Per-layer parameter perturbation (`SensitivityProfiler`), PyTorch & ONNX Runtime adapters, Monte Carlo campaign sweeps, baseline vs. candidate regression diffing | [kshar/ml/](kshar/ml/), [kshar/campaigns/](kshar/campaigns/), [kshar/analytics/diff.py](kshar/analytics/diff.py) |
| **Exporters & Frontends** | CSV, Prometheus text exposition, HDF5, Parquet, localhost JSON telemetry server (`127.0.0.1`), ANSI/Unicode TUI, and Zero-JS HTML5/CSS/SVG report builder | [kshar/analytics/exporters.py](kshar/analytics/exporters.py), [kshar/frontend/](kshar/frontend/), [kshar/api/server.py](kshar/api/server.py) |
| **Provenance & Release** | Canonical SHA-256 repository ledger (`voxion-bot`), PR numerical-drift regression gates, and CycloneDX 1.5 / SPDX 2.3 SBOM + SHA-256 release attestation CLI | [scripts/release_attest.py](scripts/release_attest.py), [scripts/pr_benchmark.py](scripts/pr_benchmark.py), [.github/workflows/voxion_bot.yml](.github/workflows/voxion_bot.yml) |

---

## Repository Structure

```text
Kshar/
|-- apps/kshar-cli/        Native C++20 standalone CLI binary (kshar-cli)
|-- benchmarks/            C++20 fault throughput, contention, Roofline, HDR jitter, and Python benchmarks
|-- cmake/                 Compiler warning flags, sanitizer configs, platform detection, install rules
|-- core/
|   |-- bindings/          nanobind Python/C++20 zero-copy extension module (kshar._core)
|   |-- include/kshar/     Public C++20 headers and versioned C ABI headers
|   +-- src/               HAL, fault injection, PRNG/watchdog engine, stress kernels, telemetry, plugins
|-- docs/                  Architecture specs, HAL notes, fault/stress references, ADRs, MkDocs/Doxygen setup
|-- examples/              Standalone C, C++20, NumPy SDC, PyTorch sensitivity, and CI regression examples
|-- kshar/                 Python SDK, campaigns, ML adapters, analytics, CLI dispatcher, Zero-JS frontend
|-- packaging/             Debian, Homebrew, and Winget packaging definitions
|-- plugins/               Reference C++20 C-ABI plugins and Python custom fault/metric plugins
|-- profiles/              Pre-defined TOML campaign profiles (SDC Monte Carlo, sensitivity, contention)
|-- schemas/               JSON schemas (campaign_v1, plugin_manifest_v1, report_v1) and trace binary spec
|-- scripts/               Policy audit (check_all.py), PR drift benchmark, release SBOM/checksum attestor
+-- tests/                 C++20 CTest verification suites, LibFuzzer harnesses, Python & integration suites
```

---

## Build and Installation

### Prerequisites

- **C++20 Toolchain**: GCC >= 13, Clang >= 17, or MSVC (Visual Studio 2022) with CMake >= 3.24 and Ninja (recommended)
- **Python Environment**: Python >= 3.11, `numpy >= 1.26`, `nanobind >= 2.2`, `scikit-build-core >= 0.10`
- **Optional ML Backends**: `torch >= 2.2` and/or `onnxruntime >= 1.17` for model sensitivity scans (`pip install -e ".[ml]"`)

### 1. Native C++20 Library, `kshar-cli`, Benchmarks & CTest

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DKSHAR_WERROR=ON \
  -DKSHAR_BUILD_CLI=ON \
  -DKSHAR_BUILD_TESTS=ON \
  -DKSHAR_BUILD_BENCHMARKS=ON \
  -DKSHAR_BUILD_EXAMPLES=ON

cmake --build build --config Release --parallel
ctest --test-dir build --output-on-failure --parallel
```

On systems with GNU Make, equivalent shortcuts are defined in [Makefile](Makefile):

```bash
make build       # Configure and compile C++20 core, CLI, tests, and examples
make test        # Run all C++20 CTest targets
make asan        # Configure, compile, and run CTest with ASan + UBSan
make tsan        # Configure, compile, and run CTest with TSan
make check       # Execute scripts/check_all.py policy, syntax, and available suites
```

To install `kshar_core`, `kshar-cli`, public headers (`include/kshar/`), and CMake package configs (`Kshar::kshar_core`):

```bash
cmake --install build --config Release --prefix /path/to/prefix
```

### 2. Python SDK & `nanobind` Extension

```bash
python -m pip install --no-build-isolation -e ".[dev]"
```

With optional ML adapters (`torch`, `onnxruntime`):

```bash
python -m pip install --no-build-isolation -e ".[all]"
```

Verify installation and compiled core linkage:

```bash
kshar --info
kshar doctor --strict
```

---

## CLI Reference

Kshar exposes both the unified Python entrypoint (`kshar` / `python -m kshar`) and the zero-dependency native C++20 binary (`kshar-cli`).

### Unified Python CLI (`kshar`)

| Command | Purpose | Key Files |
| --- | --- | --- |
| `kshar info` / `kshar doctor` | Query host CPU topology, cache line width, ISA flags, sensors, and verify native core ABI | [kshar/cli/cmd_info.py](kshar/cli/cmd_info.py) |
| `kshar fault` | Inject deterministic bit-flips, stuck-bits, bursts, precision decay, or anomalies into buffers | [kshar/cli/cmd_fault.py](kshar/cli/cmd_fault.py) |
| `kshar stress` / `kshar bench` | Run individual stress microkernels or full empirical Roofline & jitter benchmark suite | [kshar/cli/cmd_stress.py](kshar/cli/cmd_stress.py) |
| `kshar matrix` | Execute TOML/JSON campaign profiles (`profiles/*.toml`) or Cartesian sweeps | [kshar/cli/cmd_matrix.py](kshar/cli/cmd_matrix.py) |
| `kshar ml` | Profile per-layer PyTorch/ONNX numerical fragility across IEEE-754 bit regions | [kshar/cli/cmd_ml.py](kshar/cli/cmd_ml.py) |
| `kshar diff` | Compare baseline vs. candidate report JSON files against drift/regression thresholds | [kshar/cli/cmd_diff.py](kshar/cli/cmd_diff.py) |
| `kshar repro` | Validate and deterministically replay a saved `.json` replay bundle | [kshar/cli/cmd_repro.py](kshar/cli/cmd_repro.py) |
| `kshar plugin <init\|verify\|list\|run>` | Scaffold, inspect, validate, and invoke Kshar Python or native plugins | [kshar/cli/cmd_plugin.py](kshar/cli/cmd_plugin.py) |
| `kshar trace` / `kshar ui` | Render static HTML5/CSS/SVG reports, open TUI dashboard, or start `127.0.0.1` API server | [kshar/cli/cmd_ui.py](kshar/cli/cmd_ui.py) |

Example invocations:

```bash
# Hardware topology and runtime health check
kshar info --json
kshar doctor --strict

# Execute a deterministic TOML fault campaign profile
kshar matrix --profile sdc_monte_carlo --save-report report.json --save-replay replay.json

# Render a TUI report view or launch the localhost loopback HTTP telemetry server
kshar ui --report report.json
kshar ui --serve --host 127.0.0.1 --port 8765

# Compare candidate run against baseline for numerical drift or latency regressions
kshar diff base_report.json cand_report.json --json

# Deterministically replay an archived failure bundle
kshar repro --bundle replay.json --verify-stress-checksums

# Scaffold and validate a custom Python fault/metric plugin
kshar plugin init ./my_plugin --id acme.custom_fault --name "Custom Fault"
kshar plugin verify ./my_plugin
```

### Standalone Native CLI (`kshar-cli`)

When running in environments without Python installed, `kshar-cli` provides direct access to `kshar_core`:

```bash
# Query HAL topology, monotonic clock calibration, and host thermal/RSS snapshot
./build/apps/kshar-cli/kshar-cli info --json

# Inject deterministic exponent bit-flips and emit a CRC32C-verified binary trace
./build/apps/kshar-cli/kshar-cli fault --dtype float32 --kind bit_flip --region exponent \
  --numel 4096 --count 16 --seed 0x4B53484152 --trace out.ksharbin --json

# Inspect binary trace summary and event stream
./build/apps/kshar-cli/kshar-cli trace out.ksharbin --limit 16 --json
```

---

## Python & C/C++ Embedding Examples

### Zero-Copy NumPy SDC Evaluation

Refer to [examples/03_python_numpy_sdc.py](examples/03_python_numpy_sdc.py) and [examples/04_pytorch_sensitivity_scan.py](examples/04_pytorch_sensitivity_scan.py):

```python
import numpy as np
from kshar.ml import NumpyModelAdapter

def forward(params, x):
    return np.maximum(0.0, x @ params["fc1.weight"] + params["fc1.bias"])

rng = np.random.default_rng(2026)
params = {
    "fc1.weight": rng.normal(0.0, 0.75, size=(16, 32)).astype(np.float32),
    "fc1.bias": np.zeros(32, dtype=np.float32),
}
x_eval = rng.normal(0.0, 1.0, size=(64, 16)).astype(np.float32)

adapter = NumpyModelAdapter(params, forward, default_seed=42)
outcome, drift = adapter.evaluate_fault(
    x_eval, "fc1.weight", region="exponent", target_count=4, seed=1001
)
print(f"bits_flipped={outcome.bits_flipped}, rel_l2={drift.relative_l2:.4e}")
```

### Direct C++20 & C-ABI Integration

Minimal C++20 and C embedding projects using `find_package(Kshar CONFIG REQUIRED)` live in [examples/01_cpp_embed/](examples/01_cpp_embed/) and [examples/02_c_ffi_minimal/](examples/02_c_ffi_minimal/).

---

## Verification & Quality Gates

### Native Tests, Fuzzers & Benchmarks

- **C++20 Verification Suites (`tests/cpp/`)**: Bitmask determinism across all 10 dtypes & strided guards, SplitMix64/Philox orthogonality, IEEE-754 mutators, synthetic anomaly bounds, ring buffer & HDR histogram concurrency, `.kshtrace` roundtrip, HAL topology probes, watchdog preemption isolation under stress, versioned C-ABI parity, and IPC/plugin boundary fuzz matrices.
- **LibFuzzer Harnesses (`tests/fuzz/`)**: Continuous fuzzing targets (`fuzz_trace_reader`, `fuzz_plugin_validator`) compiled under ASan/UBSan in both per-commit smoke CI and nightly runs.
- **Native Microbenchmarks (`benchmarks/cpp/`)**: `kshar_bench_fault_throughput`, `kshar_bench_contention_scaling`, `kshar_bench_roofline_suite`, and `kshar_bench_hdr_jitter`, plus `bench_ringbuffer_latency` and [benchmarks/baseline/README.md](benchmarks/baseline/README.md).

Run local checks cleanly:

```bash
# Repository policy, Zero-JS audit, JSON/TOML/Python syntax, and LICENSE LF SHA-256 check
python scripts/check_all.py

# Static checks and Python test suite
ruff check kshar tests examples scripts plugins
ruff format --check kshar tests examples scripts plugins
mypy kshar tests examples scripts
pytest tests/python tests/integration

# Native CTest and benchmarks
ctest --test-dir build --output-on-failure --parallel
./build/benchmarks/cpp/kshar_bench_fault_throughput --elements 4096 --iterations 10 --json
```

### Release Attestations & SBOM Verification

Tagged releases (`v*.*.*`) invoke [.github/workflows/release.yml](.github/workflows/release.yml) and [scripts/release_attest.py](scripts/release_attest.py) to verify version/changelog/citation parity and publish:

- `SHA256SUMS.txt` and `kshar-<version>-checksums.json` (wheels, `kshar-cli`, headers, shared/static archives)
- CycloneDX 1.5 SBOM (`kshar-<version>.cdx.json`) and SPDX 2.3 SBOM (`kshar-<version>.spdx.json`)
- In-toto / SLSA provenance statement (`kshar-<version>.provenance.json`)

Verify any downloaded release bundle locally:

```bash
python scripts/release_attest.py verify \
  --assets-dir /path/to/release_assets \
  --attestations-dir /path/to/attestations \
  --version 0.1.0
```

---

## Documentation, Governance & Legal

| Resource | Link | Scope |
| --- | --- | --- |
| **Contributing Policy** | [CONTRIBUTING.md](CONTRIBUTING.md) | VL-MPL v2.1 Section 4 IP assignment, coding standards, C++/Python/Zero-JS CI gates |
| **Governance** | [GOVERNANCE.md](GOVERNANCE.md) | Single-maintainer authority (`@R-Jena`), CODEOWNERS protection, ABI/release policy |
| **Security Policy** | [SECURITY.md](SECURITY.md) | Scope distinction (fault/stress vs. parser/sandbox defects) and private reporting |
| **Changelog** | [CHANGELOG.md](CHANGELOG.md) | Version history and release deliverables |
| **Citation** | [CITATION.cff](CITATION.cff) | CFF 1.2.0 structured citation metadata |
| **License & Notices** | [LICENSE](LICENSE), [NOTICE](NOTICE) | Voxion Labs Master Proprietary License (VL-MPL) v2.1 and upstream attribution |
| **Code of Conduct** | [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) | Professional engineering conduct standards |
| **Technical Docs** | [docs/](docs/) | Deep-dive architecture, HAL, fault models, reproducibility, safety isolation, ADRs |

### License Notice

Kshar is **proprietary software** distributed under the **Voxion Labs Master Proprietary License (VL-MPL) Version 2.1**. Visibility of source code is provided strictly for academic peer-review, security auditing, and offline evaluation; commercial exploitation, public service hosting, unauthorized derivative works, redistribution, and automated AI training ingestion are prohibited without written consent from Voxion Labs. See [LICENSE](LICENSE) for full terms.

### Citation

If you reference Kshar in research or reliability evaluations, use the metadata in [CITATION.cff](CITATION.cff):

```bibtex
@software{jena2027kshar,
  author       = {Jena, Rudranarayan},
  title        = {Kshar: Cross-Platform ML Numerical Resilience, Silent Data Corruption \& Hardware-Stress Lab},
  year         = {2027},
  version      = {0.1.0},
  organization = {Voxion Labs},
  url          = {https://github.com/Voxion-Labs/Kshar}
}
```
