# System Architecture

This document defines the execution topology, memory ownership rules, ABI boundaries,
and telemetry pipeline of **Kshar** (`0.1.0`).

---

## 1. Design Principles

1. **Strict Separation of Execution and Orchestration**
   Numeric perturbation, PRNG stream arithmetic, watchdog enforcement, hardware counters,
   stress kernels, and CRC32C binary trace serialization live inside the ISO C++20 runtime
   (`kshar_core`). Python orchestrates multi-trial sweeps, ML model adapters, and analytics
   over zero-copy buffer views without re-implementing hot loops in interpreted code.
2. **Zero-JS Client Policy**
   Web-formatted outputs (`kshar/frontend/report_web/`) emit static HTML5, CSS, and inline
   SVG documents with zero client-side scripting (`<script>` tags = `0`) and zero JavaScript,
   TypeScript, Node.js, or Rust build artifacts.
3. **Keyed Determinism**
   Every RNG draw derives from explicit `SeedKey{root_seed, campaign_id, step_id, thread_id}`
   substreams (`SplitMix64` / `Philox-4x32-10`), eliminating dependence on OS thread scheduling
   or global mutable RNG state.
4. **Cross-Platform Parity**
   Core headers compile cleanly with warnings promoted to errors (`-Wall -Wextra -Wpedantic
   -Werror` on GCC/Clang; `/W4 /WX` on MSVC) across Linux (`x86_64`), Windows (`x86_64`),
   and macOS (`arm64`).

---

## 2. Layered Component Topology

```text
+-----------------------------------------------------------------------------+
|                         CLI, API & Visualization Layer                      |
|  - kshar (Python CLI: kshar/cli/app.py)                                     |
|  - kshar-cli (Standalone C++20 binary: apps/kshar-cli/main.cpp)             |
|  - kshar.api.server (Pure-stdlib loopback HTTP JSON + SSE server 127.0.0.1)  |
|  - kshar.frontend.tui (Pure-Python ANSI/Unicode terminal dashboard)         |
|  - kshar.frontend.report_web (Zero-JS static HTML5/CSS/SVG report builder)  |
+--------------------------------------+--------------------------------------+
                                       |
                                       v
+-----------------------------------------------------------------------------+
|                     Python SDK, ML Adapters & Analytics                     |
|  - kshar.campaigns: CampaignEngine, MonteCarloRunner, TOML loader, replay   |
|  - kshar.ml: NumpyModelAdapter, TorchModelAdapter, OnnxModelAdapter,        |
|              SensitivityProfiler                                            |
|  - kshar.analytics: FaultDiffAnalyzer, HdrJitter, Roofline, Exporters       |
|  - kshar.plugins: KsharPythonPlugin, PluginManager, TOML manifest validator |
+--------------------------------------+--------------------------------------+
                                       |
           nanobind PyBuffer / DLPack  |  Versioned C ABI & Native Plugin ABI
               (core/bindings/)        |  (kshar_c_api.h / plugin_abi.hpp)
                                       v
+-----------------------------------------------------------------------------+
|                       C++20 Bare-Metal Engine (kshar_core)                  |
|                                                                             |
|  +-----------------------+   +-----------------------+   +---------------+  |
|  | kshar::fault          |   | kshar::stress         |   | kshar::hal    |  |
|  | - DeterministicRng    |   | - FalseSharing        |   | - Topology    |  |
|  | - TensorView Mutator  |   | - LockContention      |   | - Timers      |  |
|  | - BitFlip/Stuck/Burst |   | - CacheLadder         |   | - MemoryGuard |  |
|  | - PrecisionDecay      |   | - BranchMisprediction |   | - Affinity    |  |
|  | - SyntheticAnomalies  |   | - SimdThroughput      |   | - Sensors/RSS |  |
|  +-----------------------+   | - TlbPressure         |   +---------------+  |
|                              | - MemoryBandwidth     |                      |
|  +-----------------------+   +-----------------------+   +---------------+  |
|  | kshar::engine         |                               | kshar::       |  |
|  | - RuntimeSession      |   +-----------------------+   | plugins       |  |
|  | - Watchdog / Scoped   |   | kshar::telemetry      |   | - Validator   |  |
|  | - Sandbox / Scheduler |   | - TelemetryRingBuffer |   | - Loader      |  |
|  +-----------------------+   | - HdrHistogram        |   | - Registry    |  |
|                              | - .ksharbin Trace I/O |   +---------------+  |
|                              | - IpcFrameEncoder/Dec |                      |
|                              +-----------------------+                      |
+-----------------------------------------------------------------------------+
```

---

## 3. Zero-Copy Memory Ownership & TensorView Contract

Kshar mutates target buffers strictly in place across strided N-dimensional memory regions
described by `kshar::TensorView` (`core/include/kshar/types.hpp`):

- **Supported Shapes**: Up to 8 dimensions (`shape[0..ndim-1]`, signed 64-bit `byte_strides[0..ndim-1]`).
- **Safety Checks (`validate_writable_tensor`)**:
  1. Rejects null `data` pointers when total element count is non-zero.
  2. Rejects non-writable views (`view.writable == false`) with `StatusCode::ReadOnlyBuffer`.
  3. Supports contiguous C-order fast paths (`view.is_c_contiguous()`) as well as non-contiguous
     slices and reversed negative-stride axes (`byte_strides[k] < 0`) safely.
- **Python Boundary (`core/bindings/`)**: `nanobind` exports `kshar._core`, borrowing writable
  NumPy `ndarray` and DLPack device/host buffers without copying payloads.

---

## 4. ABI & Plugin Architecture

- **Versioned C ABI (`core/include/kshar/kshar_c_api.h`)**: Flat C99-compatible ABI exposing
  `kshar_c_api_version()`, `kshar_probe_topology()`, `kshar_rng_*()`, `kshar_watchdog_*()`,
  fault injection wrappers, stress runners, and `kshar_crc32c()`. Tested by
  `tests/cpp/test_c_api_matrix.cpp` and `tests/integration/test_c_api_abi_compat.py`.
- **Native Plugin ABI (`core/include/kshar/plugin_abi.hpp`)**: Dynamically loaded shared
  libraries export `kshar_plugin_entry()` returning a `PluginDescriptor` validated against
  `kPluginAbiMagic`, `sizeof(PluginDescriptor)`, semantic version rules, and required function
  pointers (`fault_fn` / `stress_fn`). Wire serialization is covered by
  `validate_plugin_descriptor_bytes()`.
- **Python Plugins (`kshar/plugins/base.py`)**: Subclass `KsharPythonPlugin` with validated
  `plugin.toml` manifests conforming to `schemas/plugin_manifest_v1.schema.json`.

---

## 5. Telemetry, Trace Serialization & Provenance

```text
  Worker Threads ---(wait-free push)---> [TelemetryRingBuffer]
                                                  |
                  +-------------------------------+-------------------------------+
                  v                               v                               v
           [HdrHistogram]               [TraceWriter (.ksharbin)]        [IpcFrameEncoder]
        (p50, p95, p99, p99.9)          (CRC32C framed binary log)       (Chunked stream IPC)
```

- **Schemas**: JSON reports validate against `schemas/report_v1.schema.json`; campaigns
  against `schemas/campaign_v1.schema.json`; binary trace framing follows
  `schemas/ksharbin_v1.spec.md`.
- **Repository Provenance**: `.github/workflows/voxion_bot.yml` maintains per-commit SHA-256
  manifests (`.github/voxion-bot/ledger.json`, `repo_manifest.json`) alongside CycloneDX 1.5
  and SPDX 2.3 release SBOM verification (`scripts/release_attest.py`).

For architectural inquiries or academic citations (`CITATION.cff`), contact
`rudrajena.ventures@outlook.com`.
