# Safety, Watchdog Governance & Process Isolation

Fault injection and microarchitectural stress workloads intentionally perturb host memory and
saturate CPU/memory resources. Kshar enforces multi-layer bounds across its C++20 runtime,
HAL memory allocator, and Python API surface (`core/include/kshar/watchdog.hpp`,
`core/src/engine/sandbox.cpp`, `kshar/api/server.py`).

---

## 1. Resource Watchdog (`Watchdog` / `ScopedWatchdog`)

`Watchdog` runs an asynchronous monitor loop governed by `WatchdogPolicy`:

| Policy Field | Default | Enforcement Condition & Abort `StatusCode` |
| --- | --- | --- |
| `wall_timeout_ms` | `30,000` (30s) | Elapsed wall-clock time exceeds limit -> `StatusCode::Timeout` |
| `max_rss_bytes` | `4 GiB` | Process RSS from `hal::sample_system_sensors()` exceeds cap -> `StatusCode::MemoryLimitExceeded` |
| `max_temp_celsius` | `95.0` C | Sensor temperature exceeds cap (when exposed) -> `StatusCode::ThermalAbort` |
| `poll_interval_ms` | `25` ms | Monitor loop sleep interval between sensor checks |

Setting any bound field to `0` (or `<= 0.0` for temperature) disables that specific limit while
keeping explicit `request_abort(reason)` hooks active.

### Lifecycle & Preemption Contract

1. Use `ScopedWatchdog scoped(wd, hook, ctx);` so `wd.stop()` is guaranteed even under early
   returns or exceptions.
2. Stress barriers (`wait_stress_barrier()`) and kernel loops poll `watchdog->should_abort()`
   periodically so threads terminate cleanly without deadlocks or dangling workers.
3. Optional `AbortHook` (`void (*)(StatusCode reason, void* user_ctx) noexcept`) fires once per
   trip via atomic guard (`hook_dispatched_`).
4. `Watchdog::snapshot()` returns `WatchdogTelemetry` (`elapsed_ns`, `peak_rss_bytes`,
   `peak_temp_celsius`, `poll_count`, `abort_reason`, `last_sample`).

Preemption isolation is continuously tested under ASan/UBSan and TSan in
`tests/cpp/test_watchdog_abort.cpp` and `tests/cpp/test_watchdog_isolation_stress.cpp`.

---

## 2. Fault-Trapping Execution Sandbox (`execute_sandboxed`)

When evaluating untrusted native operations or risky strided probes, `RuntimeSession::run_guarded()`
wraps execution via `kshar::engine::execute_sandboxed(SandboxFn fn, void* user_ctx)`
(`core/src/engine/sandbox.cpp`):

- **POSIX (`Linux` / `macOS`)**: Installs scoped signal recovery (`SIGSEGV`, `SIGBUS`, `SIGFPE`,
  `SIGILL` via `sigsetjmp`/`siglongjmp`), returning `SandboxResult{status, native_signal, 0,
  fault_trapped = true}` rather than crashing the host process.
- **Windows**: Captures Win32 Structured Exception Handling (SEH) faults (`__try`/`__except`),
  populating `seh_exception_code` and `fault_trapped = true`.

---

## 3. Buffer & Guard-Page Protections

- **Read-Only Tensor Guard (`validate_writable_tensor`)**:
  All fault injectors inspect `TensorView::writable` before dereferencing `view.data`. Passing
  a read-only tensor or Python non-writable NumPy array returns `StatusCode::ReadOnlyBuffer`.
- **Negative-Stride & Bounds Validation**:
  `TensorView` dimension lengths and signed `byte_strides` are checked prior to mutation; out-of-range
  bit indices return `StatusCode::OutOfBounds` without partial writes.
- **OS Guard Pages (`hal::allocate_guarded_buffer`)**:
  Test harnesses flank allocations with `PageProtection::NoAccess` pages (`mmap`/`VirtualAlloc`)
  to trap invalid strides immediately in hardware.

---

## 4. Telemetry Server Network Isolation

The pure-Python HTTP JSON and Server-Sent Events (SSE) server (`kshar/api/server.py`) obeys
strict local-only defaults (`ServerConfig`):

- Default bind host is `127.0.0.1` (`port = 8765`).
- Non-loopback host strings are rejected with `KsharConfigError` unless `allow_remote=True` is
  explicitly provided.
- Request payloads are capped at `max_body_bytes = 2 MiB`, event queues at `max_events = 4096`,
  and optional `api_token` enforces constant-time (`hmac.compare_digest`) Bearer auth.
- HTML report output enforces a Zero-JS validation check rejecting any rendered `<script` tag
  before returning or writing files (`build_static_report_html`).
