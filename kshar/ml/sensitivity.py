# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Monte Carlo layer and bit-region numerical sensitivity scanner."""

from __future__ import annotations

import math
from collections.abc import Sequence
from dataclasses import dataclass
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import core_available, require_core
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError
from kshar.ml.base_adapter import BaseModelAdapter, InjectionOutcome, TensorTargetSpec
from kshar.ml.metrics import (
    NumericalDriftReport,
    compute_jensen_shannon_divergence,
    compute_numerical_drift,
    compute_softmax_kl_divergence,
    compute_topk_flip_rate,
)

_U64_MASK = (1 << 64) - 1


def _splitmix64(x: int) -> int:
    z = (x + 0x9E3779B97F4A7C15) & _U64_MASK
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & _U64_MASK
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & _U64_MASK
    return (z ^ (z >> 31)) & _U64_MASK


def derive_trial_seed(
    base_seed: int,
    target_index: int,
    trial_index: int,
    region_tag: int = 0,
) -> int:
    """Derive a collision-resistant 64-bit substream seed via C++20 SeedKey when available."""
    if base_seed < 0 or base_seed >= (1 << 64):
        raise KsharValidationError("base_seed must fit in unsigned 64-bit integer [0, 2^64)")
    if target_index < 0 or trial_index < 0 or region_tag < 0:
        raise KsharValidationError("target_index, trial_index, and region_tag must be >= 0")

    if core_available():
        core = require_core()
        key = core.SeedKey(
            campaign_seed=base_seed,
            run_id=target_index,
            worker_id=trial_index,
            op_id=region_tag,
        )
        subkey = core.derive_substream_key(key, target_index, trial_index, region_tag)
        rng = core.DeterministicRng(subkey)
        return int(rng.next_u64())

    acc = _splitmix64(base_seed ^ ((target_index + 1) * 0x9E3779B9))
    acc = _splitmix64(acc ^ ((trial_index + 1) * 0x85EBCA6B))
    return _splitmix64(acc ^ region_tag)


@dataclass(frozen=True, slots=True)
class SensitivityScanConfig:
    """Configuration parameters controlling Monte Carlo layer sensitivity sweeps."""

    region: Any = "exponent"
    bits_per_element: int = 1
    injection_rate: float = 0.0
    target_count: int = 1
    trials_per_target: int = 16
    base_seed: int = DEFAULT_SEED
    kl_axis: int = -1
    topk: int = 1
    compute_kl: bool = True
    non_finite_penalty: float = 1e6

    def __post_init__(self) -> None:
        if self.trials_per_target < 1:
            raise KsharValidationError("trials_per_target must be >= 1")
        if self.bits_per_element < 1 or self.bits_per_element > 64:
            raise KsharValidationError("bits_per_element must be in [1, 64]")
        if self.injection_rate < 0.0 or self.injection_rate > 1.0:
            raise KsharValidationError("injection_rate must be in [0.0, 1.0]")
        if self.target_count < 0:
            raise KsharValidationError("target_count must be >= 0")
        if self.injection_rate == 0.0 and self.target_count == 0:
            raise KsharValidationError("Either injection_rate > 0 or target_count >= 1 is required")
        if self.topk < 1:
            raise KsharValidationError("topk must be >= 1")
        if self.non_finite_penalty < 0.0:
            raise KsharValidationError("non_finite_penalty must be >= 0.0")


@dataclass(frozen=True, slots=True)
class TrialSensitivitySample:
    """Individual fault-injection trial measurement for one target tensor."""

    target_name: str
    trial_index: int
    seed: int
    injection: InjectionOutcome
    drift: NumericalDriftReport
    kl_divergence: float | None
    js_divergence: float | None
    topk_flip_rate: float | None


@dataclass(frozen=True, slots=True)
class LayerSensitivitySummary:
    """Aggregated resilience and fragility statistics for a single model target tensor."""

    target_name: str
    dtype: str
    numel: int
    trials: int
    mean_l2_error: float
    max_l2_error: float
    p95_l2_error: float
    mean_relative_l2: float
    max_relative_l2: float
    mean_cosine_similarity: float
    min_cosine_similarity: float
    mean_kl_divergence: float | None
    mean_topk_flip_rate: float | None
    non_finite_trial_count: int
    non_finite_trial_rate: float
    sensitivity_score: float
    rank: int


@dataclass(frozen=True, slots=True)
class ModelSensitivityReport:
    """Ranked multi-layer numerical fragility profile returned by sensitivity scanning."""

    backend_name: str
    baseline_shape: tuple[int, ...]
    config: SensitivityScanConfig
    layers: tuple[LayerSensitivitySummary, ...]
    samples: tuple[TrialSensitivitySample, ...]
    most_sensitive_target: str | None
    total_trials: int
    total_nan_inf_trials: int


def _can_compute_logit_metrics(
    baseline: NDArray[Any],
    kl_axis: int,
    topk: int,
) -> bool:
    if baseline.ndim < 1 or baseline.size == 0:
        return False
    norm_axis = kl_axis if kl_axis >= 0 else baseline.ndim + kl_axis
    if norm_axis < 0 or norm_axis >= baseline.ndim:
        return False
    num_classes = baseline.shape[norm_axis]
    if num_classes < 2 or topk > num_classes:
        return False
    return bool(np.all(np.isfinite(baseline)))


def _summarize_target_samples(
    spec: TensorTargetSpec,
    samples: Sequence[TrialSensitivitySample],
    non_finite_penalty: float,
) -> LayerSensitivitySummary:
    trials = len(samples)
    l2_vals: list[float] = []
    rel_l2_vals: list[float] = []
    cos_vals: list[float] = []
    kl_vals: list[float] = []
    flip_vals: list[float] = []
    non_finite_trials = 0

    for sample in samples:
        d = sample.drift
        if d.new_non_finite_count > 0 or not math.isfinite(d.l2_error):
            non_finite_trials += 1
        if math.isfinite(d.l2_error):
            l2_vals.append(d.l2_error)
        if math.isfinite(d.relative_l2):
            rel_l2_vals.append(d.relative_l2)
        if math.isfinite(d.cosine_similarity):
            cos_vals.append(d.cosine_similarity)
        if sample.kl_divergence is not None and math.isfinite(sample.kl_divergence):
            kl_vals.append(sample.kl_divergence)
        if sample.topk_flip_rate is not None:
            flip_vals.append(sample.topk_flip_rate)

    if l2_vals:
        mean_l2 = math.fsum(l2_vals) / float(len(l2_vals))
        max_l2 = max(l2_vals)
        p95_l2 = float(np.percentile(np.asarray(l2_vals, dtype=np.float64), 95.0))
    else:
        mean_l2 = math.nan
        max_l2 = math.nan
        p95_l2 = math.nan

    if rel_l2_vals:
        mean_rel_l2 = math.fsum(rel_l2_vals) / float(len(rel_l2_vals))
        max_rel_l2 = max(rel_l2_vals)
    else:
        mean_rel_l2 = math.nan
        max_rel_l2 = math.nan

    if cos_vals:
        mean_cos = math.fsum(cos_vals) / float(len(cos_vals))
        min_cos = min(cos_vals)
    else:
        mean_cos = math.nan
        min_cos = math.nan

    mean_kl: float | None = (math.fsum(kl_vals) / float(len(kl_vals))) if kl_vals else None
    mean_flip: float | None = (math.fsum(flip_vals) / float(len(flip_vals))) if flip_vals else None

    nf_rate = float(non_finite_trials) / float(trials)
    rel_component = mean_rel_l2 if math.isfinite(mean_rel_l2) else 1.0
    flip_component = mean_flip if mean_flip is not None else 0.0
    score = rel_component + (nf_rate * non_finite_penalty) + (flip_component * 10.0)

    return LayerSensitivitySummary(
        target_name=spec.name,
        dtype=spec.dtype,
        numel=spec.numel,
        trials=trials,
        mean_l2_error=mean_l2,
        max_l2_error=max_l2,
        p95_l2_error=p95_l2,
        mean_relative_l2=mean_rel_l2,
        max_relative_l2=max_rel_l2,
        mean_cosine_similarity=mean_cos,
        min_cosine_similarity=min_cos,
        mean_kl_divergence=mean_kl,
        mean_topk_flip_rate=mean_flip,
        non_finite_trial_count=non_finite_trials,
        non_finite_trial_rate=nf_rate,
        sensitivity_score=score,
        rank=0,
    )


class LayerSensitivityScanner:
    """Executes deterministic fault sweeps across model tensors and ranks fragility."""

    def __init__(self, config: SensitivityScanConfig | None = None) -> None:
        self._config = config if config is not None else SensitivityScanConfig()

    @property
    def config(self) -> SensitivityScanConfig:
        return self._config

    def scan(
        self,
        adapter: BaseModelAdapter,
        inputs: Any,
        *,
        target_names: Sequence[str] | None = None,
        region_tag: int = 0,
    ) -> ModelSensitivityReport:
        """Sweep all selected targets in ``adapter`` and rank sensitivity scores."""
        all_specs = adapter.list_targets()
        spec_map = {spec.name: spec for spec in all_specs}

        if target_names is None:
            selected_specs = [spec for spec in all_specs if spec.writable and spec.numel > 0]
        else:
            selected_specs = []
            for name in target_names:
                spec = spec_map.get(name)
                if spec is None:
                    raise KsharValidationError(f"Unknown target '{name}' in sensitivity scan")
                selected_specs.append(spec)

        if not selected_specs:
            raise KsharValidationError("Sensitivity scan requires at least one writable target")

        adapter.restore_all()
        baseline = adapter.forward(inputs)
        if baseline.size == 0:
            raise KsharValidationError("Model forward returned an empty baseline output")

        logit_metrics_enabled = self._config.compute_kl and _can_compute_logit_metrics(
            baseline, self._config.kl_axis, self._config.topk
        )

        all_samples: list[TrialSensitivitySample] = []
        raw_summaries: list[LayerSensitivitySummary] = []

        for target_idx, spec in enumerate(selected_specs):
            target_samples: list[TrialSensitivitySample] = []
            for trial_idx in range(self._config.trials_per_target):
                seed = derive_trial_seed(
                    self._config.base_seed,
                    target_idx,
                    trial_idx,
                    region_tag,
                )
                try:
                    outcome = adapter.inject_bitflips(
                        spec.name,
                        region=self._config.region,
                        bits_per_element=self._config.bits_per_element,
                        injection_rate=self._config.injection_rate,
                        target_count=self._config.target_count,
                        seed=seed,
                    )
                    perturbed = adapter.forward(inputs)
                    drift = compute_numerical_drift(baseline, perturbed)

                    kl_val: float | None = None
                    js_val: float | None = None
                    flip_val: float | None = None
                    if logit_metrics_enabled:
                        kl_val = compute_softmax_kl_divergence(
                            baseline, perturbed, axis=self._config.kl_axis
                        )
                        js_val = compute_jensen_shannon_divergence(
                            baseline, perturbed, axis=self._config.kl_axis
                        )
                        flip_val = compute_topk_flip_rate(
                            baseline,
                            perturbed,
                            k=self._config.topk,
                            axis=self._config.kl_axis,
                        )
                    sample = TrialSensitivitySample(
                        target_name=spec.name,
                        trial_index=trial_idx,
                        seed=seed,
                        injection=outcome,
                        drift=drift,
                        kl_divergence=kl_val,
                        js_divergence=js_val,
                        topk_flip_rate=flip_val,
                    )
                    target_samples.append(sample)
                    all_samples.append(sample)
                finally:
                    adapter.restore_target(spec.name)

            summary = _summarize_target_samples(
                spec,
                target_samples,
                self._config.non_finite_penalty,
            )
            raw_summaries.append(summary)

        sorted_raw = sorted(
            raw_summaries,
            key=lambda item: (-item.sensitivity_score, item.target_name),
        )
        ranked = tuple(
            LayerSensitivitySummary(
                target_name=item.target_name,
                dtype=item.dtype,
                numel=item.numel,
                trials=item.trials,
                mean_l2_error=item.mean_l2_error,
                max_l2_error=item.max_l2_error,
                p95_l2_error=item.p95_l2_error,
                mean_relative_l2=item.mean_relative_l2,
                max_relative_l2=item.max_relative_l2,
                mean_cosine_similarity=item.mean_cosine_similarity,
                min_cosine_similarity=item.min_cosine_similarity,
                mean_kl_divergence=item.mean_kl_divergence,
                mean_topk_flip_rate=item.mean_topk_flip_rate,
                non_finite_trial_count=item.non_finite_trial_count,
                non_finite_trial_rate=item.non_finite_trial_rate,
                sensitivity_score=item.sensitivity_score,
                rank=idx + 1,
            )
            for idx, item in enumerate(sorted_raw)
        )

        total_nf_trials = sum(layer.non_finite_trial_count for layer in ranked)
        return ModelSensitivityReport(
            backend_name=adapter.backend_name,
            baseline_shape=tuple(int(d) for d in baseline.shape),
            config=self._config,
            layers=ranked,
            samples=tuple(all_samples),
            most_sensitive_target=ranked[0].target_name if ranked else None,
            total_trials=len(all_samples),
            total_nan_inf_trials=total_nf_trials,
        )


def scan_model_sensitivity(
    adapter: BaseModelAdapter,
    inputs: Any,
    *,
    config: SensitivityScanConfig | None = None,
    target_names: Sequence[str] | None = None,
) -> ModelSensitivityReport:
    """Convenience functional wrapper for ``LayerSensitivityScanner.scan``."""
    scanner = LayerSensitivityScanner(config=config)
    return scanner.scan(adapter, inputs, target_names=target_names)


def scan_bit_region_sensitivity(
    adapter: BaseModelAdapter,
    inputs: Any,
    target_name: str,
    *,
    regions: Sequence[str] = ("sign", "exponent", "exponent_msb", "mantissa", "mantissa_msb"),
    trials_per_region: int = 16,
    target_count: int = 1,
    injection_rate: float = 0.0,
    base_seed: int = DEFAULT_SEED,
) -> dict[str, LayerSensitivitySummary]:
    """Compare IEEE-754 bit-region sensitivity across one specific model target."""
    if not regions:
        raise KsharValidationError("regions must be a non-empty sequence")

    results: dict[str, LayerSensitivitySummary] = {}
    for region_idx, region_name in enumerate(regions):
        cfg = SensitivityScanConfig(
            region=region_name,
            injection_rate=injection_rate,
            target_count=target_count,
            trials_per_target=trials_per_region,
            base_seed=base_seed,
        )
        scanner = LayerSensitivityScanner(config=cfg)
        report = scanner.scan(
            adapter,
            inputs,
            target_names=[target_name],
            region_tag=region_idx,
        )
        results[region_name] = report.layers[0]
    return results
