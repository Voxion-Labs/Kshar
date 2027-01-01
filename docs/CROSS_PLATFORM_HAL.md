# Cross-Platform Hardware Abstraction Layer (HAL)

The Kshar HAL (`core/include/kshar/hal.hpp`, `core/src/hal/`) abstracts OS-specific timing,
topology discovery, thread-to-core affinity, page-guarded memory allocation, and host sensor
sampling behind a uniform C++20 `noexcept` interface across Linux, Windows, and macOS.

---

## 1. Source File Layout

| Component | Implementation | Responsibilities |
| --- | --- | --- |
| **Timers** | `core/src/hal/timer.cpp` | Hardware timestamp counters, serialized fences, clock calibration |
| **Topology** | `core/src/hal/topology.cpp` | Core counts, NUMA count, RAM size, L1d/L2/L3 cache sizes, AVX2/NEON probes |
| **Memory Guard** | `core/src/hal/memory_guard.cpp` | Aligned heap allocations and guard-page mapped regions |
| **Sensors** | `core/src/hal/sensors.cpp` | Process resident set size (RSS), CPU temperature, CPU frequency |
| **Affinity (Linux)** | `core/src/hal/affinity_linux.cpp` | `pthread_setaffinity_np` / `sched_getcpu` core pinning |
| **Affinity (Windows)** | `core/src/hal/affinity_windows.cpp` | `SetThreadAffinityMask` / `GetCurrentProcessorNumber` |
| **Affinity (macOS)** | `core/src/hal/affinity_macos.cpp` | Mach thread affinity policy tags (`THREAD_AFFINITY_POLICY`) |

---

## 2. Monotonic Timers & Hardware Counters

```text
+-----------------------------------------------------------------------------+
|                          kshar::hal::ClockSource                            |
+----------------------+------------------------------------------------------+
| Enum Value           | Platform / Backing Mechanism                         |
+----------------------+------------------------------------------------------+
| RdtscInvariant       | x86_64 CPUID invariant TSC + LFENCE/RDTSCP fences    |
| RdtscRaw             | x86_64 RDTSC when invariant flag is unavailable      |
| Arm64Cntvct          | ARM64/Apple Silicon CNTVCT_EL0 / CNTFRQ_EL0          |
| WinQpc               | Windows QueryPerformanceCounter / Frequency          |
| MachAbsolute         | macOS mach_continuous_time / timebase_info           |
| PosixMonotonic       | POSIX clock_gettime(CLOCK_MONOTONIC_RAW / MONOTONIC) |
+----------------------+------------------------------------------------------+
```

- `read_monotonic_ticks()`: Low-overhead unsynchronized tick read.
- `read_serialized_ticks_start()` / `read_serialized_ticks_end()`: Fenced reads (`LFENCE`/`RDTSCP`
  or `ISB`) for sub-microsecond benchmark brackets.
- `timer_calibration()`: Returns `TimerCalibration{ticks_per_sec, ns_per_tick, source,
  invariant_tsc}` computed without dynamic heap allocation.
- `monotonic_ns()` / `ticks_to_ns(ticks, cal)`: Monotonic nanosecond timestamps calibrated to
  the detected clock source.

---

## 3. CPU Topology & ISA Capability Probing

`probe_topology()` returns `TopologyInfo`:

- `logical_cores`, `physical_cores`, `numa_nodes`
- `page_size_bytes` (default `4096U` / OS-reported page size, e.g. `16384U` on Apple Silicon)
- `cache_line_bytes` (default `64U` / probed line width)
- `total_ram_bytes`, `l1d_bytes`, `l2_bytes`, `l3_bytes`
- SIMD flags: `has_avx2` (`CPUID` leaf 7 / `XGETBV` OSXSAVE check) and `has_neon`
- `arch_name` and `os_name`

Fallback rules ensure single-core containers or virtualized runners without sysfs/cache leaves
report sane bounded defaults (`physical_cores >= 1`, `logical_cores >= 1`).

---

## 4. Guarded Allocations & Page Protection

- `allocate_guarded_buffer(bytes, out_buf)` / `free_guarded_buffer(buf)`:
  Maps usable user memory flanked by `PageProtection::NoAccess` virtual guard pages via
  `mmap`/`mprotect` (POSIX) or `VirtualAlloc`/`VirtualProtect` (Windows) so out-of-bounds
  strided accesses fault deterministically in test harnesses.
- `protect_buffer(ptr, bytes, prot)`: Switches existing regions between `NoAccess`,
  `ReadOnly`, and `ReadWrite`.
- `aligned_alloc_bytes(alignment, bytes)` / `aligned_free_bytes(ptr)`: Cross-platform aligned
  heap allocator (`std::aligned_alloc` / `_aligned_malloc`) used by stress buffers to prevent
  false sharing across `cache_line_bytes` boundaries.

---

## 5. Thread Affinity & System Sensors

- `pin_current_thread_to_core(core_index)`: Binds worker threads to explicit logical cores for
  cache-hierarchy and false-sharing measurements (best-effort on macOS Mach affinity hints).
- `sample_system_sensors()`: Populates `SystemTelemetrySnapshot`:
  - `process_rss_bytes` (`/proc/self/statm` on Linux, `GetProcessMemoryInfo` on Windows,
    `mach_task_basic_info` on macOS)
  - `cpu_temp_celsius` & `temp_available` (thermal sysfs zones / platform probes when exposed)
  - `cpu_freq_mhz` & `freq_available`
- The runtime `Watchdog` (`core/src/engine/watchdog.cpp`) polls `sample_system_sensors()` and
  `monotonic_ns()` on its configured `poll_interval_ms` cadence to trigger deterministic
  preemption upon threshold breaches.
