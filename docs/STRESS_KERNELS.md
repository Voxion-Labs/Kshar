# Hardware-Stress Kernels & Empirical Roofline

Kshar provides seven multi-threaded C++20 stress kernels (`core/include/kshar/stress.hpp`,
`core/src/stress/`) engineered to induce controlled microarchitectural contention, measure
sustained bandwidth, and evaluate tail-latency stability under `Watchdog` governance.

---

## 1. Kernel Catalog (`StressKind`)

| `StressKind` | File | Targeted Subsystem & Measurement |
| --- | --- | --- |
| `FalseSharing` | `false_sharing.cpp` | Cross-core L1d/MESI cache-line invalidation vs. cache-line-padded baseline (`padded_baseline`) |
| `LockContention` | `lock_contention.cpp` | Contention scaling across `StdMutex`, `SpinLockTtas` (test-and-test-and-set), and `AtomicCas` |
| `CacheLadder` | `cache_ladder.cpp` | Pointer-chasing latency across `working_set_bytes` (L1/L2/L3/DRAM transitions) with `stride_bytes` |
| `BranchMisprediction` | `branch_misprediction.cpp` | Randomized vs. biased branch targets (`taken_probability`) exposing front-end pipeline flushes |
| `SimdThroughput` | `simd_throughput.cpp` | Vectorized FMA loop (`AVX2`/`NEON`) vs. explicit `force_scalar` path over `vector_elements` |
| `TlbPressure` | `tlb_pressure.cpp` | Strided multi-page walks across `span_bytes` at `page_stride_bytes` triggering dTLB misses |
| `MemoryBandwidth` | `memory_bandwidth.cpp` | Multi-threaded `STREAM`-style sequential read/write/triad traffic across `buffer_bytes_per_thread` |

---

## 2. Common Configuration & Synchronization

Every kernel spec embeds `StressCommonConfig`:

```cpp
struct StressCommonConfig {
    std::uint32_t threads = 0U;            // 0 selects hardware concurrency clamped safely
    std::uint64_t duration_ms = 250U;      // Target execution window
    std::uint64_t max_iterations = 0U;   // Optional iteration cap (0 = duration-driven)
    bool pin_threads = true;               // Best-effort core pinning via kshar::hal
    std::uint64_t seed = 0x9E3779B97F4A7C15ULL;
};
```

Worker threads synchronize at `wait_stress_barrier(barrier, total_threads, cancel_flag, watchdog)`
before starting kernel timers so thread-spawn latency never skews measured throughput.
Each kernel populates `StressResult`:

- `status`: `StatusCode::Ok`, or `StatusCode::Timeout` / `StatusCode::MemoryLimitExceeded` /
  `StatusCode::ThermalAbort` upon watchdog trip
- `threads_used`, `total_ops`, `bytes_touched`, `elapsed_ns`
- `ops_per_sec`, `ns_per_op`, `bandwidth_gbps` (`bytes_touched / elapsed_ns`, finalized by
  `finalize_stress_metrics()`)
- `checksum`: Deterministic reduction digest verified by `kshar repro --verify-stress-checksums`
- `aborted_by_watchdog`: Boolean flag indicating clean mid-run preemption

---

## 3. Empirical Roofline & Contention Analysis

Python analytics (`kshar/analytics/roofline.py`, `kshar bench`) and native C++20 harnesses
(`benchmarks/cpp/`) compose `SimdThroughput` and `MemoryBandwidth` metrics into an empirical
Roofline model:

```text
  Arithmetic Intensity I = total_flops / bytes_moved
  Attainable Peak P(I)   = min(peak_compute_gflops, I * peak_bandwidth_gbps)
```

Measured `WorkloadRooflinePoint` coordinates highlight whether a kernel or ML operator is
memory-bandwidth-bound (`I < ridge_point`) or compute-bound (`I >= ridge_point`) and render
into logarithmic SVG Roofline charts via `render_svg_roofline_plot()`.

---

## 4. Watchdog Integration & Safe Preemption

Long-running stress loops periodically check both internal `duration_ms`/`max_iterations`
bounds and `watchdog->should_abort()`. Under `tests/cpp/test_watchdog_isolation_stress.cpp`:
- Pre-tripped thermal aborts prevent runaway execution immediately (`StatusCode::ThermalAbort`).
- Short `wall_timeout_ms` thresholds cleanly preempt high-iteration `SimdThroughput` and
  `MemoryBandwidth` kernels without leaking threads or corrupting telemetry structs.
