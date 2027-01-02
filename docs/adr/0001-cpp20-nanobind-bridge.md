# ADR 0001: C++20 Core Engine with `nanobind` Zero-Copy Python Bridge

- **Status:** Accepted
- **Date:** 2026-12-15
- **Owners:** Voxion Labs (`@R-Jena`, `rudrajena.ventures@outlook.com`)
- **Affected Paths:** `core/`, `core/bindings/`, `CMakeLists.txt`, `pyproject.toml`, `kshar/__init__.py`

---

## Context

Kshar executes two distinct classes of work:
1. Bit-level memory corruption (`Float64`, `Float32`, `Float16`, `BFloat16`, `Float8E4M3`,
   `Float8E5M2`, `Int32`, `Int16`, `Int8`, `UInt8`), keyed PRNG counter arithmetic, lock-free
   ring buffers, HDR latency histograms, and multi-threaded hardware-stress microkernels that
   require deterministic native execution without interpreter overhead or GC interference.
2. ML experimentation orchestration, NumPy/PyTorch/ONNX model adapters, TOML campaign loading,
   and comparative analytics written cleanly in Python (`kshar.*`).

Crossing the Python/native boundary must avoid copying multi-megabyte tensor weights on every
fault-injection trial while keeping compilation fast, ABI surface explicit, and wheel packaging
portable across Linux, Windows, and macOS via `scikit-build-core`.

---

## Decision

1. Implement all deterministic execution, fault models, HAL probes, stress kernels, watchdog
   preemption, and binary telemetry codecs inside an ISO C++20 static/shared target
   (`kshar_core` in `core/`).
2. Expose Python bindings exclusively via `nanobind >= 2.2` (`core/bindings/`, building the
   extension module `kshar._core`), accepting `nb::ndarray` zero-copy writable host buffers
   validated directly against `kshar::TensorView`.
3. Maintain a parallel C99-compatible ABI (`core/include/kshar/kshar_c_api.h`) and native
   dynamic plugin ABI (`core/include/kshar/plugin_abi.hpp`) so `kshar-cli`, C applications,
   and dynamically loaded shared plugins operate without linking Python.

---

## Alternatives Considered

- **Pure Python + NumPy Vectorized Bit Ops:**
  - *Rejected:* Strided view mutation without full-array copies is awkward for sub-byte/16-bit
    custom float formats (`Float8E4M3`, `BFloat16`), cannot implement multi-threaded OS-pinned
    microarchitectural stress kernels or signal/SEH sandboxing, and blurs latency telemetry.
- **`pybind11`:**
  - *Rejected:* Heavier template instantiation overhead, larger stripped wheel binaries, and
    less compact `nb::ndarray` zero-copy view ergonomics relative to `nanobind`.
- **Rust + PyO3:**
  - *Rejected:* Violates the repository's C++20/Python single-toolchain standard and explicit
    zero-Rust policy (`scripts/check_all.py`, `.github/voxion-bot/policy.json`).

---

## Consequences

### Positive
- Zero-copy in-place mutation of NumPy arrays and DLPack buffers with strict writability and
  bounds checks (`StatusCode::ReadOnlyBuffer`, `StatusCode::OutOfBounds`).
- Compact wheel builds across Python 3.11–3.13 via `scikit-build-core` and `cibuildwheel`.
- Core C++20 logic builds and runs under standalone CTest, Clang-Tidy (`WarningsAsErrors`),
  ASan/UBSan, TSan, and LibFuzzer without Python runtime coupling.

### Trade-offs
- Requires a C++20 compiler (`GCC >= 13`, `Clang >= 17`, or MSVC VS 2022) and CMake `>= 3.24`
  when installing from source (`pip install --no-build-isolation`).
- PyBuffer/DLPack views enforce explicit writability flags; read-only tensor views fail early
  and must be cloned explicitly by callers before perturbation.
