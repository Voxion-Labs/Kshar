# Troubleshooting & Diagnostics

Common build, runtime, policy, and platform diagnostic steps for **Kshar**.

---

## 1. Quick Health Check (`kshar doctor`)

Run the built-in diagnostic check first to isolate whether a failure originates in Python
packaging, native extension compilation, HAL timers, or repository schemas:

```bash
kshar --info
kshar doctor --strict --json
```

---

## 2. Build & Extension Loading Errors

### `KsharBuildError: Compiled C++20 extension module 'kshar._core' is unavailable`
- **Cause**: The package was imported directly from source or installed without building the
  C++20 `nanobind` target (`KSHAR_BUILD_PYTHON=ON`).
- **Fix**: Ensure CMake >= 3.24, a C++20 compiler, `nanobind >= 2.2`, and `scikit-build-core`
  are available, then build editable wheels cleanly:
  ```bash
  python -m pip install --no-build-isolation -e ".[dev]"
  ```

### Compiler Warning Failures (`KSHAR_WERROR=ON`)
- Core targets enable `-Wall -Wextra -Wpedantic -Werror` (GCC/Clang) and `/W4 /WX` (MSVC).
- C++20 code must also satisfy `.clang-tidy` (`WarningsAsErrors: '*'`) and `.clang-format`
  (`ColumnLimit: 100`).

---

## 3. Runtime `StatusCode` Diagnostics

| Error / `StatusCode` | Meaning | Resolution |
| --- | --- | --- |
| `ReadOnlyBuffer` | Input `TensorView` or NumPy buffer is marked non-writable | Pass a writable contiguous or strided array (`arr.setflags(write=True)` or copy) |
| `OutOfBounds` | Explicit bit index `>= total_bits` or invalid plugin lookup key | Clamp `explicit_bit_index < dtype_size_bytes(dtype) * 8` |
| `UnsupportedDType` | Integer dtype paired with floating-only region (`Exponent`/`Mantissa`) | Use `BitRegion::Any`, `ExplicitBit`, or cast tensor to floating dtype |
| `PluginAbiMismatch` | Shared library descriptor magic, struct size, ABI version, or header size invalid | Recompile plugin against matching `core/include/kshar/plugin_abi.hpp` |
| `CorruptTrace` | `.ksharbin` magic mismatch, truncated frame, or CRC32C checksum failure | Re-generate trace or verify complete file write via `TraceWriter::close()` |
| `MemoryLimitExceeded` | IPC frame buffer limit or Watchdog `max_rss_bytes` exceeded | Increase decoder capacity or tune `WatchdogPolicy.max_rss_bytes` |
| `Timeout` / `ThermalAbort` | Watchdog wall-clock or thermal threshold reached mid-run | Increase `wall_timeout_ms` or disable unused limits with `0` |

---

## 4. Platform & Sensor Quirks

- **Thermal Sensor Reads Return `-1.0` (`temp_available = false`)**:
  Containers, CI runners, and sandboxed VMs often omit `/sys/class/thermal` hardware zones or
  privileged ACPI queries. Watchdog thermal checks automatically skip when `temp_available`
  is `false`; `cpu_temp_celsius == -1.0` is expected in headless environments.
- **macOS Thread Affinity**:
  macOS uses scheduler affinity tag hints (`THREAD_AFFINITY_POLICY`) rather than strict hard
  core pinning (`affinity_macos.cpp`). Variance across core counts is normal on Apple Silicon.

---

## 5. Optional ML Frameworks & Policy Checks

- **Optional `torch` / `onnxruntime` Missing**:
  Tests marked `@pytest.mark.ml_optional` and `kshar ml` adapters require `pip install -e ".[ml]"`.
  Core NumPy SDC (`NumpyModelAdapter`) operates without PyTorch or ONNX Runtime.
- **Repository Integrity Failures (`scripts/check_all.py`)**:
  - `LICENSE SHA-256 mismatch`: Check out `LICENSE` with Unix `LF` line endings (see
    `.gitattributes` `text eol=lf` before running on Windows with `core.autocrlf=true`).
  - `Zero-JS violation`: Ensure no `.js`, `.ts`, `.mjs`, `.cjs`, `.rs`, `node_modules`, or
    `<script` tags exist anywhere in the workspace or rendered HTML outputs.

For unresolved issues or defect reports, see `SECURITY.md` or contact
`rudrajena.ventures@outlook.com`.
