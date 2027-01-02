# Reproducibility & Deterministic Replay

Kshar guarantees bit-exact reproducibility across threads, compiler targets, and OS platforms
when campaigns run with explicit seeds and identical input tensor states.

---

## 1. Keyed PRNG Substreams (`DeterministicRng`)

Global mutable PRNG state introduces nondeterminism whenever worker thread scheduling varies.
Kshar eliminates scheduling sensitivity via `DeterministicRng`
(`core/include/kshar/types.hpp`, `core/src/engine/prng.cpp`):

- **Seed Initialization**:
  - `SplitMix64` expands single 64-bit seeds into non-zero internal state.
  - Keyed `SeedKey{root_seed, campaign_id, step_id, thread_id}` produces independent
    cryptographic-style counter streams using `Philox-4x32-10`, ensuring orthogonality across
    campaigns, time steps, and threads.
- **Deterministic Index & Mask Sampling**:
  - `resolve_bit_mask()` (`core/src/fault/ieee754_injector.cpp`) selects bit offsets strictly
    within the active `BitRegion` via uniform integer draws.
  - `sample_unique_indices()` selects exact, non-overlapping element offsets when
    `target_count > 0`.
- **Sharded Dispatch (`DeterministicScheduler`)**:
  `RuntimeSession::make_rng(worker_id, op_id)` constructs an isolated `DeterministicRng` per
  `(shard, operation)`, guaranteeing identical outputs across different logical core counts.

Cross-ISA mask parity, strided padding immunity, negative strides, and orthogonality are
continuously verified by `tests/cpp/test_cross_isa_bitmask_determinism.cpp` and
`tests/cpp/test_prng_determinism.cpp`.

---

## 2. Canonical Campaign Digests (`config_digest_sha256`)

TOML and JSON campaign definitions (`profiles/*.toml`, `kshar matrix`) are normalized using
`canonical_json_bytes()` and hashed via SHA-256 (`compute_config_digest()` in
`kshar/campaigns/loader.py`). Whitespace, comment formatting, and map key insertion order do
not alter the resulting `config_digest_sha256`.

---

## 3. Immutable Replay Bundles (`ReplayBundle`)

Completed campaign runs can export self-contained verification bundles (`ReplayBundle` in
`kshar/campaigns/replay.py`):

```text
  CampaignExecutionResult
    |-- fault_reports   --[sorted canonical JSON]--> expected_fault_fingerprint_sha256
    |-- stress_results  --[reduction digests]------> expected_stress_checksums
    +-- ml_report       --[layer sensitivity]------> expected_ml_top_target / score
```

Stored fields inside a `.json` replay bundle (`schema_version = 1`):

- `campaign_id`, `seed`, `config_digest_sha256`, `campaign_spec`
- `expected_fault_fingerprint_sha256` (SHA-256 of deterministic mutated element & bit counts)
- `expected_stress_checksums` (deterministic reduction checksums returned by stress kernels)
- `expected_ml_top_target` and `expected_ml_top_score`

### Generating & Replaying via CLI

```bash
# Run a campaign and export both report and deterministic replay bundle
kshar matrix --profile sdc_monte_carlo --save-report report.json --save-replay replay.json

# Verify deterministic re-execution (bit counts and fault fingerprints)
kshar repro --bundle replay.json --json

# Strictly enforce matching stress kernel reduction checksums as well
kshar repro --bundle replay.json --verify-stress-checksums --save-report replayed.json
```

`load_replay_bundle()` recomputes the specification digest on load and raises
`KsharTraceError` / `KsharValidationError` if the bundle payload has been modified after
export.

---

## 4. Regression & Numerical Drift Verification

To validate numerical stability across code changes, `scripts/pr_benchmark.py` runs
deterministic baseline vs. candidate collections and checks bounded drift metrics:

- Fault throughput and HDR latency percentiles (`p50`, `p95`, `p99`, `p99_9`)
- Empirical Roofline arithmetic intensity and `MemoryBandwidth` (`STREAM`) saturation
- ML layer output divergence (`relative_l2`, `cosine_similarity`, KL/JS divergence, and
  `non_finite_rate`) evaluated deterministically via `FaultDiffAnalyzer` (`kshar diff`)

For reproduction inquiries or archival bundle questions, contact
`rudrajena.ventures@outlook.com`.
