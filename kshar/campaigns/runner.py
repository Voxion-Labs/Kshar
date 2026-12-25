# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Campaign execution engine unifying C++20 fault, stress, ML, and Monte Carlo runs."""

from __future__ import annotations

import json
import math
import platform
import time
from collections.abc import Mapping
from dataclasses import dataclass
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import ABI_VERSION, __version__, core_available, require_core
from kshar.campaigns.loader import (
    CampaignSpec,
    load_campaign,
    parse_campaign_mapping,
    validate_report_payload,
)
from kshar.campaigns.monte_carlo import (
    MonteCarloConfig,
    MonteCarloSummary,
    run_model_monte_carlo,
    run_sweep_matrix,
    run_tensor_monte_carlo,
    summarize_latencies_ns,
)
from kshar.exceptions import KsharValidationError, KsharWatchdogError
from kshar.ml.base_adapter import BaseModelAdapter, InjectionOutcome, inject_host_buffer
from kshar.ml.sensitivity import (
    LayerSensitivityScanner,
    ModelSensitivityReport,
    SensitivityScanConfig,
)


def _finite_or_none(value: float | None) -> float | None:
    if value is None or not math.isfinite(value):
        return None
    return value


@dataclass(frozen=True, slots=True)
class StressExecutionRecord:
    """Structured result emitted by one C++20 hardware-stress execution."""

    kind: str
    threads_used: int
    total_ops: int
    elapsed_ns: int
    ops_per_sec: float
    bytes_transferred: int
    gib_per_sec: float
    checksum: int


@dataclass(frozen=True, slots=True)
class EnvironmentSnapshot:
    """Host platform and hardware topology metadata captured at campaign runtime."""

    kshar_version: str
    core_abi_version: int
    os: str
    arch: str
    logical_cores: int
    physical_cores: int
    cache_line_bytes: int
    has_avx2: bool
    has_neon: bool


@dataclass(frozen=True, slots=True)
class CampaignExecutionResult:
    """Complete immutable outcome of a single campaign run."""

    spec: CampaignSpec
    run_id: str
    status: str
    created_utc: str
    duration_ms: float
    environment: EnvironmentSnapshot
    fault_reports: tuple[InjectionOutcome, ...]
    stress_results: tuple[StressExecutionRecord, ...]
    ml_report: ModelSensitivityReport | None
    monte_carlo_summaries: tuple[MonteCarloSummary, ...]
    hdr_summary: dict[str, int | float] | None

    def to_report_dict(self) -> dict[str, Any]:
        """Serialize this execution outcome into a ``report_v1.schema.json`` dictionary."""
        env_dict: dict[str, Any] = {
            "kshar_version": self.environment.kshar_version,
            "core_abi_version": self.environment.core_abi_version,
            "os": self.environment.os,
            "arch": self.environment.arch,
            "logical_cores": self.environment.logical_cores,
            "physical_cores": self.environment.physical_cores,
            "cache_line_bytes": self.environment.cache_line_bytes,
            "has_avx2": self.environment.has_avx2,
            "has_neon": self.environment.has_neon,
        }
        report: dict[str, Any] = {
            "schema_version": 1,
            "run_id": self.run_id,
            "campaign_id": self.spec.campaign_id,
            "campaign_name": self.spec.name,
            "status": self.status,
            "created_utc": self.created_utc,
            "duration_ms": self.duration_ms,
            "seed": self.spec.seed,
            "config_digest_sha256": self.spec.config_digest_sha256,
            "environment": env_dict,
            "fault_reports": [
                {
                    "target_name": r.target_name,
                    "dtype": r.dtype,
                    "total_elements": r.total_elements,
                    "elements_mutated": r.elements_mutated,
                    "bits_flipped": r.bits_flipped,
                    "nan_inf_induced": r.nan_inf_induced,
                    "subnormals_induced": r.subnormals_induced,
                    "elapsed_ns": r.elapsed_ns,
                    "seed": r.seed,
                }
                for r in self.fault_reports
            ],
            "stress_results": [
                {
                    "kind": s.kind,
                    "threads_used": s.threads_used,
                    "total_ops": s.total_ops,
                    "elapsed_ns": s.elapsed_ns,
                    "ops_per_sec": s.ops_per_sec,
                    "bytes_transferred": s.bytes_transferred,
                    "gib_per_sec": s.gib_per_sec,
                }
                for s in self.stress_results
            ],
        }
        if self.hdr_summary is not None:
            report["hdr_summary"] = dict(self.hdr_summary)
        if self.ml_report is not None:
            report["ml_sensitivity"] = {
                "backend_name": self.ml_report.backend_name,
                "baseline_shape": list(self.ml_report.baseline_shape),
                "most_sensitive_target": self.ml_report.most_sensitive_target,
                "total_trials": self.ml_report.total_trials,
                "total_nan_inf_trials": self.ml_report.total_nan_inf_trials,
                "layers": [
                    {
                        "target_name": layer.target_name,
                        "dtype": layer.dtype,
                        "numel": layer.numel,
                        "trials": layer.trials,
                        "mean_l2_error": _finite_or_none(layer.mean_l2_error),
                        "max_l2_error": _finite_or_none(layer.max_l2_error),
                        "p95_l2_error": _finite_or_none(layer.p95_l2_error),
                        "mean_relative_l2": _finite_or_none(layer.mean_relative_l2),
                        "max_relative_l2": _finite_or_none(layer.max_relative_l2),
                        "mean_cosine_similarity": _finite_or_none(layer.mean_cosine_similarity),
                        "min_cosine_similarity": _finite_or_none(layer.min_cosine_similarity),
                        "mean_kl_divergence": _finite_or_none(layer.mean_kl_divergence),
                        "mean_topk_flip_rate": _finite_or_none(layer.mean_topk_flip_rate),
                        "non_finite_trial_count": layer.non_finite_trial_count,
                        "non_finite_trial_rate": layer.non_finite_trial_rate,
                        "sensitivity_score": layer.sensitivity_score,
                        "rank": layer.rank,
                    }
                    for layer in self.ml_report.layers
                ],
            }
        return report


def capture_environment() -> EnvironmentSnapshot:
    """Probe live host hardware topology via C++20 HAL when compiled."""
    if core_available():
        core = require_core()
        topo = core.probe_topology()
        return EnvironmentSnapshot(
            kshar_version=__version__,
            core_abi_version=ABI_VERSION,
            os=str(topo.os_name or platform.system().lower()),
            arch=str(topo.arch_name or platform.machine().lower()),
            logical_cores=max(1, int(topo.logical_cores)),
            physical_cores=max(1, int(topo.physical_cores)),
            cache_line_bytes=max(16, int(topo.cache_line_bytes)),
            has_avx2=bool(topo.has_avx2),
            has_neon=bool(topo.has_neon),
        )
    return EnvironmentSnapshot(
        kshar_version=__version__,
        core_abi_version=ABI_VERSION,
        os=platform.system().lower() or "unknown",
        arch=platform.machine().lower() or "unknown",
        logical_cores=1,
        physical_cores=1,
        cache_line_bytes=64,
        has_avx2=False,
        has_neon=False,
    )


def _execute_stress(spec: CampaignSpec) -> StressExecutionRecord:
    if spec.stress is None:
        raise KsharValidationError("Stress execution requires a [stress] specification")
    core = require_core()
    s_cfg = spec.stress
    kind = str(s_cfg["kind"])

    common = core.StressCommonConfig(
        threads=int(s_cfg.get("threads", 2)),
        duration_ms=int(s_cfg.get("duration_ms", 10)),
        max_iterations=int(s_cfg.get("max_iterations", 2048)),
        pin_threads=spec.pin_threads,
        seed=spec.seed,
    )

    if kind == "false_sharing":
        res = core.run_false_sharing(
            core.FalseSharingSpec(
                common=common,
                padded_baseline=bool(s_cfg.get("padded_baseline", False)),
                stride_bytes=int(s_cfg.get("stride_bytes", 8)),
            )
        )
    elif kind == "lock_contention":
        prim_name = str(s_cfg.get("primitive", "spin_lock_ttas"))
        prim_map = {
            "std_mutex": core.ContentionPrimitive.STD_MUTEX,
            "spin_lock_ttas": core.ContentionPrimitive.SPIN_LOCK_TTAS,
            "atomic_cas": core.ContentionPrimitive.ATOMIC_CAS,
        }
        if prim_name not in prim_map:
            raise KsharValidationError(f"Unsupported contention primitive '{prim_name}'")
        res = core.run_lock_contention(
            core.LockContentionSpec(common=common, primitive=prim_map[prim_name])
        )
    elif kind == "cache_ladder":
        res = core.run_cache_ladder(
            core.CacheLadderSpec(
                common=common,
                working_set_bytes=int(s_cfg.get("working_set_bytes", 32768)),
                stride_bytes=int(s_cfg.get("stride_bytes", 64)),
            )
        )
    elif kind == "branch_misprediction":
        res = core.run_branch_misprediction(
            core.BranchMispredictionSpec(
                common=common,
                taken_probability=float(s_cfg.get("taken_probability", 0.5)),
            )
        )
    elif kind == "simd_throughput":
        res = core.run_simd_throughput(
            core.SimdThroughputSpec(
                common=common,
                vector_elements=int(s_cfg.get("vector_elements", 4096)),
                force_scalar=bool(s_cfg.get("force_scalar", False)),
            )
        )
    elif kind == "tlb_pressure":
        num_pages = int(s_cfg.get("num_pages", 256))
        stride = int(s_cfg.get("stride_bytes", 4096))
        res = core.run_tlb_pressure(
            core.TlbPressureSpec(
                common=common,
                span_bytes=num_pages * stride,
                page_stride_bytes=stride,
            )
        )
    elif kind == "memory_bandwidth":
        res = core.run_memory_bandwidth(
            core.MemoryBandwidthSpec(
                common=common,
                buffer_bytes_per_thread=int(s_cfg.get("working_set_bytes", 1024 * 1024)),
            )
        )
    else:
        raise KsharValidationError(f"Unsupported stress kind '{kind}'")

    if res.aborted_by_watchdog:
        raise KsharWatchdogError(f"Stress kernel '{kind}' aborted by watchdog")
    if res.status != core.StatusCode.OK:
        msg = str(core.status_message(res.status))
        raise KsharValidationError(f"Stress kernel '{kind}' failed: {msg}")

    return StressExecutionRecord(
        kind=kind,
        threads_used=int(res.threads_used),
        total_ops=int(res.total_ops),
        elapsed_ns=int(res.elapsed_ns),
        ops_per_sec=float(res.ops_per_sec),
        bytes_transferred=int(res.bytes_touched),
        gib_per_sec=float(res.bandwidth_gbps),
        checksum=int(res.checksum),
    )


def _default_target_tensor(spec: CampaignSpec) -> NDArray[Any]:
    dtype_str = str(spec.fault.get("dtype", "float32")) if spec.fault else "float32"
    dtype = np.float64 if dtype_str == "float64" else np.float32
    return np.linspace(1.0, 64.0, 1024, dtype=dtype)


def _resolve_campaign(
    spec_or_path: CampaignSpec | Mapping[str, Any] | str | Path,
) -> CampaignSpec:
    if isinstance(spec_or_path, CampaignSpec):
        return spec_or_path
    if isinstance(spec_or_path, Mapping):
        return parse_campaign_mapping(spec_or_path)
    return load_campaign(spec_or_path)


def run_campaign(
    spec_or_path: CampaignSpec | Mapping[str, Any] | str | Path,
    *,
    model_adapter: BaseModelAdapter | None = None,
    model_inputs: Any = None,
    target_array: NDArray[Any] | None = None,
) -> CampaignExecutionResult:
    """Execute a validated campaign specification across fault, stress, ML, or Monte Carlo."""
    spec = _resolve_campaign(spec_or_path)
    env = capture_environment()
    t0 = time.perf_counter_ns()

    fault_reports: list[InjectionOutcome] = []
    stress_results: list[StressExecutionRecord] = []
    mc_summaries: list[MonteCarloSummary] = []
    ml_report: ModelSensitivityReport | None = None
    latencies_ns: list[int] = []

    if spec.mode == "baseline":
        if model_adapter is not None:
            model_adapter.restore_all()
            _ = model_adapter.forward(model_inputs)
        if spec.stress is not None:
            s_rec = _execute_stress(spec)
            stress_results.append(s_rec)
            latencies_ns.append(s_rec.elapsed_ns)

    elif spec.mode == "fault":
        if spec.fault is None:
            raise KsharValidationError("Campaign with mode='fault' requires a [fault] section")
        buf = target_array if target_array is not None else _default_target_tensor(spec)
        outcome = inject_host_buffer(
            buf,
            target_name="campaign_target",
            region=str(spec.fault.get("region", "any")),
            explicit_bit_index=int(spec.fault.get("explicit_bit_index", 0)),
            bits_per_element=int(spec.fault.get("bits_per_element", 1)),
            injection_rate=float(spec.fault.get("injection_rate", 0.0)),
            target_count=int(spec.fault.get("target_count", 1)),
            seed=spec.seed,
        )
        fault_reports.append(outcome)
        latencies_ns.append(outcome.elapsed_ns)

    elif spec.mode == "stress":
        s_rec = _execute_stress(spec)
        stress_results.append(s_rec)
        latencies_ns.append(s_rec.elapsed_ns)

    elif spec.mode == "ml_sensitivity":
        if model_adapter is None or model_inputs is None:
            raise KsharValidationError(
                "Campaign mode='ml_sensitivity' requires both model_adapter and model_inputs"
            )
        ml_cfg = spec.ml or {}
        f_cfg = spec.fault or {}
        scan_cfg = SensitivityScanConfig(
            region=str(f_cfg.get("region", "exponent")),
            bits_per_element=int(f_cfg.get("bits_per_element", 1)),
            injection_rate=float(f_cfg.get("injection_rate", 0.0)),
            target_count=int(f_cfg.get("target_count", 1)),
            trials_per_target=int(ml_cfg.get("trials_per_target", 8)),
            base_seed=spec.seed,
            kl_axis=int(ml_cfg.get("kl_axis", -1)),
            topk=int(ml_cfg.get("topk", 1)),
            compute_kl=bool(ml_cfg.get("compute_kl", True)),
            non_finite_penalty=float(ml_cfg.get("non_finite_penalty", 1e6)),
        )
        targets_raw = ml_cfg.get("target_names")
        target_names = [str(t) for t in targets_raw] if isinstance(targets_raw, list) else None
        ml_report = LayerSensitivityScanner(scan_cfg).scan(
            model_adapter, model_inputs, target_names=target_names
        )
        for sample in ml_report.samples:
            fault_reports.append(sample.injection)
            latencies_ns.append(sample.injection.elapsed_ns)

    elif spec.mode == "monte_carlo":
        sweep_cfg = spec.sweep or {}
        f_cfg = spec.fault or {}
        trials = int(sweep_cfg.get("trials", 16))
        mc_cfg = MonteCarloConfig(
            trials=trials,
            min_trials=min(4, trials),
            region=str(f_cfg.get("region", "exponent")),
            bits_per_element=int(f_cfg.get("bits_per_element", 1)),
            injection_rate=float(f_cfg.get("injection_rate", 0.0)),
            target_count=int(f_cfg.get("target_count", 1)),
            base_seed=spec.seed,
        )
        if model_adapter is not None and model_inputs is not None:
            targets = model_adapter.list_targets()
            if not targets:
                raise KsharValidationError("model_adapter exposes no targets for monte_carlo")
            summary = run_model_monte_carlo(model_adapter, model_inputs, targets[0].name, mc_cfg)
        else:
            buf = target_array if target_array is not None else _default_target_tensor(spec)
            summary = run_tensor_monte_carlo(buf, config=mc_cfg, target_name="campaign_target")
        mc_summaries.append(summary)
        for outcome in summary.outcomes:
            fault_reports.append(outcome)
            latencies_ns.append(outcome.elapsed_ns)

    elif spec.mode == "matrix":
        sweep_cfg = spec.sweep or {}
        regions_raw = sweep_cfg.get("regions", ["mantissa", "exponent"])
        counts_raw = sweep_cfg.get("target_counts", [1, 4])
        trials = int(sweep_cfg.get("trials", 8))
        buf = target_array if target_array is not None else _default_target_tensor(spec)
        cell_summaries = run_sweep_matrix(
            buf,
            regions=[str(r) for r in regions_raw],
            target_counts=[int(c) for c in counts_raw],
            trials_per_cell=trials,
            base_seed=spec.seed,
            target_name="campaign_matrix_target",
        )
        mc_summaries.extend(cell_summaries)
        for cell in cell_summaries:
            for outcome in cell.outcomes:
                fault_reports.append(outcome)
                latencies_ns.append(outcome.elapsed_ns)

    else:
        raise KsharValidationError(f"Unsupported campaign execution mode '{spec.mode}'")

    duration_ms = float(max(1, time.perf_counter_ns() - t0)) / 1e6
    run_id = f"{spec.campaign_id}-{spec.seed:016x}"
    created_utc = datetime.now(tz=UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
    result = CampaignExecutionResult(
        spec=spec,
        run_id=run_id,
        status="ok",
        created_utc=created_utc,
        duration_ms=duration_ms,
        environment=env,
        fault_reports=tuple(fault_reports),
        stress_results=tuple(stress_results),
        ml_report=ml_report,
        monte_carlo_summaries=tuple(mc_summaries),
        hdr_summary=summarize_latencies_ns(latencies_ns),
    )
    validate_report_payload(result.to_report_dict())
    return result


def save_report_json(result: CampaignExecutionResult, out_path: str | Path) -> Path:
    """Persist validated campaign execution report JSON to ``out_path``."""
    dest = Path(out_path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    payload = result.to_report_dict()
    validate_report_payload(payload)
    dest.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return dest
