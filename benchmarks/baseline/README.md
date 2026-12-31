# Kshar Baseline Benchmarks & Regression Reference

This directory defines the methodology, invocation matrix, and regression gating bounds for measuring Kshar C++20 kernel performance, Python dispatch overhead, and numerical drift stability across releases and pull requests.

> **Measurement Policy:** Canonical baseline numbers depend on CPU microarchitecture, core count, memory channel bandwidth, and kernel scheduler state. Never hardcode fabricated numbers; generate a baseline JSON report on the target runner/host in `Release` mode and compare candidate runs against it via `kshar diff`.

---

## 1. Benchmark Harnesses

### A. Native C++20 Ring-Buffer & HdrHistogram Latency (`benchmarks/bench_ringbuffer_latency.cpp`)
Measures SPSC and MPSC wait-free/lock-free queue latency and `HdrHistogram` tail quantiles (`p50`, `p95`, `p99`, `p99.9`).

```bash
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DKSHAR_BUILD_BENCHMARKS=ON -DKSHAR_BUILD_PYTHON=OFF
cmake --build build-bench --config Release --target bench_ringbuffer_latency
./build-bench/benchmarks/bench_ringbuffer_latency --samples 100000 --warmup 10000 --capacity 4096 --producers 4 --pin
```

Key options:
- `--samples N` (default `100000`): timed event samples per run.
- `--warmup N` (default `10000`): untimed warm-up iterations prior to capture.
- `--capacity C` (default `4096`): bounded ring-buffer slot count.
- `--producers P` (default `4`): concurrent producer thread count for MPSC contention runs.
- `--pin` / `--no-pin`: toggle CPU core pinning via Kshar HAL.

### B. Zero-Copy Fault Injector & Bridge Overhead (`benchmarks/bench_injector_overhead.py`)
Separates total Python call wall time from native C++20 bit-flip kernel execution (`dispatch_overhead_ns`), reporting element scan rate (`elements_per_sec`) and effective bandwidth (`throughput_gib_per_sec`).

```bash
python benchmarks/bench_injector_overhead.py --elements 262144 --iterations 200 --rate 0.001 --dtype float32 --region exponent --seed 2026 --json
```

Supported dtypes: `float32`, `float64`, `float16`. Supported regions follow `kshar.api.VALID_BIT_REGIONS` (`any`, `sign`, `exponent`, `mantissa`, `exponent_msb`, `mantissa_msb`, `explicit_bit`).

### C. Unified CLI Stress, Roofline & ML Suites (`kshar bench` / `kshar matrix` / `kshar ml`)
```bash
# Multi-kernel hardware throughput + Williams Roofline ceiling estimation
kshar bench --threads 4 --max-iterations 4096 --roofline --json > baseline_bench.json

# Built-in baseline verification campaign profile
kshar matrix --profile baseline_verification --save-report baseline_campaign.json --save-replay baseline.replay.json
```

---

## 2. Measurement & Environment Rules

1. **Always measure in Release builds (`-DCMAKE_BUILD_TYPE=Release`):** Do not capture latency or bandwidth baselines under ASan, UBSan, TSan, or `Debug` builds. Sanitizer builds validate memory safety and thread correctness separately.
2. **Preserve warm-up isolation:** Always keep warm-up passes ahead of timed collection so instruction caches, allocator pools, and CPU frequency governors reach steady state.
3. **Lock seeds and capture topology:** Record deterministic seeds, `config_digest_sha256`, and host topology metadata (`os`, `arch`, `physical_cores`, `logical_cores`, `cache_line_bytes`, `has_avx2`, `has_neon`) in every JSON report.
4. **Validate schemas:** Baseline and candidate report payloads must pass `schemas/report.schema.json` (`kshar.campaigns.loader.validate_report_payload`).

---

## 3. Default Regression Thresholds (`kshar diff`)

Cross-run regression gating in `kshar.analytics.RegressionThresholds` (`kshar/analytics/diff.py`) uses the following default bounds:

| Metric Dimension | Default Limit | Comparison Direction |
| :--- | :--- | :--- |
| `max_latency_p99_regression_ratio` | `0.20` (20%) | Lower is better (`hdr_summary.p99`) |
| `max_throughput_drop_ratio` | `0.15` (15%) | Higher is better (`ops_per_sec`) |
| `max_bandwidth_drop_ratio` | `0.15` (15%) | Higher is better (`gib_per_sec`) |
| `max_sensitivity_score_increase_ratio` | `0.25` (25%) | Lower is better (`ml_sensitivity.layers`) |
| `max_relative_l2_delta` | `0.05` | Lower is better (`mean_relative_l2`) |
| `max_kl_delta` | `0.10` | Lower is better (`mean_kl_divergence`) |
| `max_non_finite_rate_delta` | `0.0` | Strict zero increase (`non_finite_trial_rate`) |

Run CLI or Python regression gating against a captured baseline:

```bash
kshar diff baseline_campaign.json candidate_campaign.json --format markdown --out diff_report.md
python examples/05_ci_regression_gate.py
```

---

## 4. Reporting & Visualization

- **Terminal Inspection:** `kshar ui --report candidate_campaign.json`
- **Replay Verification:** `kshar repro baseline.replay.json`
- **Static Zero-JS HTML/SVG Report:** `kshar.frontend.write_static_report(candidate_doc, "artifacts/report.html", diff_against=baseline_doc)`
