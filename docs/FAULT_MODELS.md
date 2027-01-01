# Fault Models & Deterministic Perturbation

Kshar models silent data corruption (SDC), bit-level hardware instability, and numerical
precision degradation inside `core/include/kshar/fault.hpp` and `core/src/fault/`.

---

## 1. Supported Data Types & Bit Geometries (`FloatBitLayout`)

Every supported `kshar::DType` maps to a compile-time `FloatBitLayout` (`sign_bits`,
`exponent_bits`, `mantissa_bits`, `exponent_bias`, `has_inf`):

| `DType` | Width | Sign Bits | Exponent Bits | Mantissa Bits | Exp Bias | Has Inf |
| --- | --- | --- | --- | --- | --- | --- |
| `DType::Float64` | 64 | 1 | 11 | 52 | 1023 | Yes |
| `DType::Float32` | 32 | 1 | 8 | 23 | 127 | Yes |
| `DType::Float16` | 16 | 1 | 5 | 10 | 15 | Yes |
| `DType::BFloat16` | 16 | 1 | 8 | 7 | 127 | Yes |
| `DType::Float8E4M3` | 8 | 1 | 4 | 3 | 7 | No |
| `DType::Float8E5M2` | 8 | 1 | 5 | 2 | 15 | Yes |
| `DType::Int32` | 32 | 1 | 0 | 0 | 0 | No |
| `DType::Int16` | 16 | 1 | 0 | 0 | 0 | No |
| `DType::Int8` | 8 | 1 | 0 | 0 | 0 | No |
| `DType::UInt8` | 8 | 0 | 0 | 0 | 0 | No |

Helper predicates `is_bits_nan_or_inf(raw_bits, dtype)` and `is_bits_subnormal(raw_bits, dtype)`
handle IEEE-754 exponent saturation and `Float8E4M3` NaN encoding (`exp == 0xF && mant == 0x7`)
without invoking host FPU exceptions.

---

## 2. Targeted Bit Regions (`BitRegion`)

`resolve_bit_mask(dtype, spec, rng, out_mask)` derives a valid XOR bit mask bounded strictly
within `[0, total_bits)`:

- `BitRegion::Any`: Samples uniformly from all `total_bits` bits.
- `BitRegion::Sign`: Selects the sign MSB (`total_bits - 1`); returns
  `StatusCode::UnsupportedDType` for `UInt8`.
- `BitRegion::Exponent`: Selects uniformly within `[mantissa_bits, mantissa_bits + exponent_bits)`;
  rejected for integer dtypes.
- `BitRegion::Mantissa`: Selects uniformly within `[0, mantissa_bits)`; rejected for integers.
- `BitRegion::ExponentMsb`: Selects the exponent MSB (`mantissa_bits + exponent_bits - 1`).
- `BitRegion::MantissaMsb`: Selects the mantissa MSB (`mantissa_bits - 1`).
- `BitRegion::ExplicitBit`: Selects bit `spec.explicit_bit_index`; returns
  `StatusCode::OutOfBounds` if `explicit_bit_index >= layout.total_bits`.

---

## 3. Fault Injection Engines (`FaultKind`)

### Bit-Flip (`inject_tensor_bitflips` — `FaultKind::BitFlip`)
Specified via `BitFlipSpec{region, explicit_bit_index, bits_per_element, injection_rate, target_count}`:
- Exact count mode (`target_count > 0`): Uses `rng.sample_unique_indices()` over `[0, total_elements)`
  so every selected coordinate is unique and `elements_mutated == min(target_count, total_elements)`.
- Probabilistic rate mode (`target_count == 0`, `injection_rate` in `[0.0, 1.0]`): Traverses
  elements cleanly across strided axes and draws bit masks deterministically.

### Stuck-Bit (`apply_stuck_bit_faults` — `FaultKind::StuckAtZero`, `FaultKind::StuckAtOne`)
Specified via `StuckBitSpec{region, explicit_bit_index, stuck_to_one, cell_count, spatial_clustering}`:
Applies persistent bitwise `AND ~mask` (stuck-at-0) or `OR mask` (stuck-at-1) faults with
configurable spatial clustering across adjacent tensor offsets.

### Multi-Bit Burst (`apply_burst_faults` — `FaultKind::Burst`)
Specified via `BurstFaultSpec{burst_bit_width, adjacent_elements, burst_count, random_burst_mask}`:
Corrupts contiguous runs of `adjacent_elements` across `burst_bit_width`-bit windows to
emulate bus/SRAM multi-cell upsets.

### Precision Decay (`apply_precision_decay` — `FaultKind::PrecisionDecay`)
Specified via `PrecisionDecaySpec{simulated_dtype, rounding, drift_scale, flush_subnormals_to_zero}`:
Quantizes floating-point tensors into reduced formats (`Float16`, `BFloat16`, `Float8E4M3`,
`Int8`) using `RoundingMode::NearestEven`, `RoundingMode::TruncateZero`, or keyed
`RoundingMode::Stochastic`, optionally flushing subnormals to signed zero.

### Synthetic Anomalies (`apply_synthetic_anomaly`)
Covers `FaultKind::NanCascade`, `FaultKind::SubnormalStorm`, `FaultKind::BitRot`, and
`FaultKind::ReductionScramble` specified via `SyntheticAnomalySpec{kind, target_count,
intensity, quiet_nan, tile_size}`. `run_nan_cascade` skips elements already matching
`is_bits_nan_or_inf()` across overlapping spatial tiles so reported `elements_mutated` matches
induced non-finite counts cleanly.

---

## 4. FaultReport & Campaign Dispatch

All engines return explicit `StatusCode` values and populate `FaultReport`:
- `total_elements`, `elements_mutated`, `bits_flipped`, `nan_inf_induced`,
  `subnormals_induced`, and `elapsed_ns`.
- `execute_fault_campaign(view, spec, rng, out_report)` dispatches `FaultCampaignSpec` to the
  configured engine under uniform validation (`validate_writable_tensor`).
