# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Unified Python SDK facade for fault injection, stress, ML sensitivity, and analytics."""

from __future__ import annotations

import json
import platform
import time
from collections.abc import Mapping, Sequence
from pathlib import Path
from typing import Any

import numpy as np
from numpy.typing import ArrayLike, NDArray

from kshar import (
    ABI_VERSION,
    __version__,
    core_available,
    core_build_version,
    require_core,
)
from kshar.analytics import (
    JitterAnalysisReport,
    RegressionThresholds,
    ReportDiffResult,
    ReportInput,
    RooflineCeiling,
    analyze_jitter,
    ceiling_from_stress_records,
    diff_reports,
    estimate_topology_ceiling,
    export_csv_summary,
    export_json,
    export_markdown_summary,
    export_prometheus_metrics,
    format_diff_markdown,
)
from kshar.api.schemas import (
    CampaignRunRequest,
    CampaignRunResponse,
    DiffRequest,
    DiffResponse,
    FaultRequest,
    FaultResponse,
    HealthStatusResponse,
    PluginInvokeRequest,
    PluginInvokeResponse,
    PluginListResponse,
    StressRequest,
    StressResponse,
    SystemInfoResponse,
)
from kshar.campaigns import (
    CampaignExecutionResult,
    CampaignSpec,
    MonteCarloConfig,
    MonteCarloSummary,
    ReplayBundle,
    ReplayVerificationResult,
    load_campaign,
    replay_campaign,
    run_campaign,
    run_tensor_monte_carlo,
)
from kshar.config import KsharConfig
from kshar.exceptions import KsharValidationError
from kshar.ml import (
    BaseModelAdapter,
    InjectionOutcome,
    LayerSensitivityScanner,
    ModelSensitivityReport,
    NumericalDriftReport,
    NumpyForwardFn,
    NumpyModelAdapter,
    OnnxModelAdapter,
    SensitivityScanConfig,
    TorchModelAdapter,
    compute_numerical_drift,
    inject_host_buffer,
)
from kshar.plugins import PluginManager, compute_array_digest_u64

_DEFAULT_PROFILES_DIR = Path(__file__).resolve().parent.parent.parent / "profiles"


class KsharClient:
    """High-level facade orchestrating native HAL, fault, stress, ML, campaigns, and plugins."""

    def __init__(
        self,
        config: KsharConfig | None = None,
        *,
        plugin_dirs: Sequence[Path] | None = None,
        profiles_dir: Path | None = None,
    ) -> None:
        self._config = config if config is not None else KsharConfig()
        self._profiles_dir = profiles_dir if profiles_dir is not None else _DEFAULT_PROFILES_DIR
        self._plugin_manager = PluginManager()
        self._started_monotonic = time.monotonic()

        dirs_to_scan = plugin_dirs if plugin_dirs is not None else self._config.plugin_dirs
        if dirs_to_scan:
            self._plugin_manager.discover_and_load(dirs_to_scan)

    @property
    def config(self) -> KsharConfig:
        """Active immutable runtime configuration."""
        return self._config

    @property
    def plugins(self) -> PluginManager:
        """Managed registry spanning C++20 native and Python plugins."""
        return self._plugin_manager

    def close(self) -> None:
        """Release registered plugins and clean up native registry handles."""
        self._plugin_manager.clear()

    def __enter__(self) -> KsharClient:
        return self

    def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        self.close()

    def health(self) -> HealthStatusResponse:
        """Return runtime readiness, native core availability, and client uptime."""
        avail = core_available()
        return HealthStatusResponse(
            status="ok" if avail else "degraded",
            kshar_version=__version__,
            core_available=avail,
            core_abi_version=ABI_VERSION,
            uptime_sec=max(0.0, time.monotonic() - self._started_monotonic),
        )

    def system_info(self) -> SystemInfoResponse:
        """Probe host CPU, cache hierarchy, ISA extensions, and live system sensors."""
        if core_available():
            core = require_core()
            topo = core.probe_topology()
            sensors = core.sample_system_sensors()
            return SystemInfoResponse(
                kshar_version=__version__,
                core_build_version=core_build_version(),
                core_abi_version=ABI_VERSION,
                os=str(topo.os_name or platform.system().lower()),
                arch=str(topo.arch_name or platform.machine().lower()),
                logical_cores=max(1, int(topo.logical_cores)),
                physical_cores=max(1, int(topo.physical_cores)),
                numa_nodes=max(1, int(topo.numa_nodes)),
                page_size_bytes=int(topo.page_size_bytes),
                cache_line_bytes=int(topo.cache_line_bytes),
                total_ram_bytes=int(topo.total_ram_bytes),
                l1d_bytes=int(topo.l1d_bytes),
                l2_bytes=int(topo.l2_bytes),
                l3_bytes=int(topo.l3_bytes),
                has_avx2=bool(topo.has_avx2),
                has_neon=bool(topo.has_neon),
                process_rss_bytes=int(sensors.process_rss_bytes),
                cpu_temp_celsius=float(sensors.cpu_temp_celsius),
                cpu_freq_mhz=float(sensors.cpu_freq_mhz),
            )
        return SystemInfoResponse(
            kshar_version=__version__,
            core_build_version="uncompiled",
            core_abi_version=ABI_VERSION,
            os=platform.system().lower() or "unknown",
            arch=platform.machine().lower() or "unknown",
            logical_cores=1,
            physical_cores=1,
            numa_nodes=1,
            page_size_bytes=4096,
            cache_line_bytes=64,
            total_ram_bytes=0,
            l1d_bytes=0,
            l2_bytes=0,
            l3_bytes=0,
            has_avx2=False,
            has_neon=False,
            process_rss_bytes=0,
            cpu_temp_celsius=-1.0,
            cpu_freq_mhz=0.0,
        )

    def inject_array(
        self,
        array: NDArray[Any],
        *,
        region: str = "exponent",
        explicit_bit_index: int = 0,
        bits_per_element: int = 1,
        injection_rate: float = 0.0,
        target_count: int = 1,
        seed: int | None = None,
        target_name: str = "tensor",
    ) -> tuple[InjectionOutcome, NumericalDriftReport]:
        """Inject zero-copy faults into ``array`` in-place and measure numerical drift."""
        baseline = np.array(array, copy=True)
        effective_seed = self._config.seed if seed is None else seed
        outcome = inject_host_buffer(
            array,
            target_name=target_name,
            region=region,
            explicit_bit_index=explicit_bit_index,
            bits_per_element=bits_per_element,
            injection_rate=injection_rate,
            target_count=target_count,
            seed=effective_seed,
        )
        drift = compute_numerical_drift(baseline, array)
        return outcome, drift

    def run_fault_request(self, req: FaultRequest | Mapping[str, Any]) -> FaultResponse:
        """Validate and execute a ``FaultRequest`` returning structured ``FaultResponse``."""
        parsed = req if isinstance(req, FaultRequest) else FaultRequest.from_dict(req)
        if parsed.dtype == "bfloat16":
            raise KsharValidationError(
                "NumPy host buffers do not support bfloat16 directly; use TorchModelAdapter"
            )
        np_dtype = np.dtype(parsed.dtype)
        if parsed.values is not None:
            buf = np.asarray(parsed.values, dtype=np_dtype).reshape(parsed.shape).copy()
        else:
            total = int(np.prod(parsed.shape))
            if np.issubdtype(np_dtype, np.floating):
                buf = np.linspace(1.0, 16.0, total, dtype=np_dtype).reshape(parsed.shape)
            else:
                buf = np.arange(total, dtype=np_dtype).reshape(parsed.shape)

        outcome, drift = self.inject_array(
            buf,
            region=parsed.region,
            explicit_bit_index=parsed.explicit_bit_index,
            bits_per_element=parsed.bits_per_element,
            injection_rate=parsed.injection_rate,
            target_count=parsed.target_count,
            seed=parsed.seed,
            target_name="api_fault_target",
        )
        return FaultResponse(
            status="ok",
            dtype=outcome.dtype,
            total_elements=outcome.total_elements,
            elements_mutated=outcome.elements_mutated,
            bits_flipped=outcome.bits_flipped,
            nan_inf_induced=outcome.nan_inf_induced,
            subnormals_induced=outcome.subnormals_induced,
            elapsed_ns=outcome.elapsed_ns,
            seed=outcome.seed,
            relative_l2=drift.relative_l2,
            max_ulp_distance=drift.max_ulp_distance,
            digest_u64=compute_array_digest_u64(buf),
        )

    def run_stress(self, req: StressRequest | Mapping[str, Any]) -> StressResponse:
        """Execute a validated hardware-stress microbenchmark via campaign runner."""
        parsed = req if isinstance(req, StressRequest) else StressRequest.from_dict(req)
        stress_block: dict[str, Any] = {
            "kind": parsed.kind,
            "threads": parsed.threads,
            "duration_ms": parsed.duration_ms,
        }
        if parsed.max_iterations > 0:
            stress_block["max_iterations"] = parsed.max_iterations
        stress_block.update(parsed.params)

        payload: dict[str, Any] = {
            "schema_version": 1,
            "campaign": {
                "id": f"kshar.api.{parsed.kind}",
                "name": f"API Stress ({parsed.kind})",
                "mode": "stress",
            },
            "reproducibility": {
                "campaign_seed": parsed.seed,
                "pin_threads": parsed.pin_threads,
            },
            "stress": stress_block,
        }
        res = run_campaign(payload)
        rec = res.stress_results[0]
        ns_per_op = float(rec.elapsed_ns) / float(max(1, rec.total_ops))
        return StressResponse(
            kind=rec.kind,
            threads_used=rec.threads_used,
            total_ops=rec.total_ops,
            elapsed_ns=rec.elapsed_ns,
            ops_per_sec=rec.ops_per_sec,
            ns_per_op=ns_per_op,
            bytes_transferred=rec.bytes_transferred,
            gib_per_sec=rec.gib_per_sec,
            checksum=rec.checksum,
            aborted_by_watchdog=False,
        )

    def analyze_latency(
        self,
        samples_ns: ArrayLike,
        *,
        mad_z_threshold: float = 4.5,
    ) -> JitterAnalysisReport:
        """Compute latency quantiles, RFC 3550 jitter, autocorrelation, and spike indices."""
        return analyze_jitter(samples_ns, mad_z_threshold=mad_z_threshold)

    def build_roofline(self, stress_records: Sequence[Any] | None = None) -> RooflineCeiling:
        """Construct an empirical Roofline ceiling from stress results or host topology."""
        if stress_records:
            return ceiling_from_stress_records(stress_records)
        return estimate_topology_ceiling()

    def numpy_adapter(
        self,
        params: Mapping[str, Any],
        forward_fn: NumpyForwardFn,
        *,
        copy_inputs: bool = False,
    ) -> NumpyModelAdapter:
        """Wrap pure-NumPy parameters and forward function in ``NumpyModelAdapter``."""
        return NumpyModelAdapter(
            params,
            forward_fn,
            default_seed=self._config.seed,
            copy_inputs=copy_inputs,
        )

    def torch_adapter(
        self,
        model: Any,
        *,
        include_buffers: bool = False,
        force_eval: bool = True,
    ) -> TorchModelAdapter:
        """Wrap a PyTorch ``nn.Module`` in ``TorchModelAdapter``."""
        return TorchModelAdapter(
            model,
            include_buffers=include_buffers,
            force_eval=force_eval,
            default_seed=self._config.seed,
        )

    def onnx_adapter(
        self,
        session_or_path: Any,
        input_tensors: Mapping[str, Any] | None = None,
        *,
        mutate_initializers: bool = False,
    ) -> OnnxModelAdapter:
        """Wrap an ONNX Runtime session or model file in ``OnnxModelAdapter``."""
        return OnnxModelAdapter(
            session_or_path,
            input_tensors=input_tensors,
            mutate_initializers=mutate_initializers,
            default_seed=self._config.seed,
        )

    def scan_sensitivity(
        self,
        adapter: BaseModelAdapter,
        inputs: Any,
        *,
        config: SensitivityScanConfig | None = None,
        target_names: Sequence[str] | None = None,
    ) -> ModelSensitivityReport:
        """Execute deterministic per-layer numerical sensitivity sweep over ``adapter``."""
        cfg = (
            config
            if config is not None
            else SensitivityScanConfig(base_seed=self._config.seed)
        )
        return LayerSensitivityScanner(cfg).scan(adapter, inputs, target_names=target_names)

    def list_profiles(self) -> tuple[str, ...]:
        """List built-in experiment profile stems from ``profiles/``."""
        if not self._profiles_dir.is_dir():
            return ()
        return tuple(sorted(p.stem for p in self._profiles_dir.glob("*.toml")))

    def run_profile(
        self,
        profile_name: str,
        *,
        model_adapter: BaseModelAdapter | None = None,
        model_inputs: Any = None,
        target_array: NDArray[Any] | None = None,
        seed_override: int | None = None,
    ) -> CampaignExecutionResult:
        """Load and execute a built-in campaign profile by stem or filename."""
        clean = profile_name[:-5] if profile_name.endswith(".toml") else profile_name
        profile_path = self._profiles_dir / f"{clean}.toml"
        if not profile_path.is_file():
            known = ", ".join(self.list_profiles()) or "<none>"
            raise KsharValidationError(f"Unknown profile '{profile_name}' (available: {known})")

        spec = load_campaign(profile_path)
        if seed_override is not None:
            raw = dict(spec.raw)
            repro = dict(raw.get("reproducibility", {}))
            repro["campaign_seed"] = seed_override
            raw["reproducibility"] = repro
            return run_campaign(
                raw,
                model_adapter=model_adapter,
                model_inputs=model_inputs,
                target_array=target_array,
            )
        return run_campaign(
            spec,
            model_adapter=model_adapter,
            model_inputs=model_inputs,
            target_array=target_array,
        )

    def run_campaign(
        self,
        spec_or_path: CampaignSpec | Mapping[str, Any] | str | Path,
        *,
        model_adapter: BaseModelAdapter | None = None,
        model_inputs: Any = None,
        target_array: NDArray[Any] | None = None,
    ) -> CampaignExecutionResult:
        """Execute a validated campaign specification or TOML/JSON path."""
        return run_campaign(
            spec_or_path,
            model_adapter=model_adapter,
            model_inputs=model_inputs,
            target_array=target_array,
        )

    def run_campaign_request(
        self, req: CampaignRunRequest | Mapping[str, Any]
    ) -> CampaignRunResponse:
        """Execute an inline campaign payload or profile request returning serialized JSON."""
        parsed = req if isinstance(req, CampaignRunRequest) else CampaignRunRequest.from_dict(req)
        if parsed.profile_name is not None:
            res = self.run_profile(parsed.profile_name, seed_override=parsed.seed_override)
        elif parsed.campaign is not None:
            payload = dict(parsed.campaign)
            if parsed.seed_override is not None:
                repro = dict(payload.get("reproducibility", {}))
                repro["campaign_seed"] = parsed.seed_override
                payload["reproducibility"] = repro
            res = run_campaign(payload)
        else:
            raise KsharValidationError("CampaignRunRequest requires campaign or profile_name")

        return CampaignRunResponse(
            run_id=res.run_id,
            campaign_id=res.spec.campaign_id,
            status=res.status,
            created_utc=res.created_utc,
            duration_ms=res.duration_ms,
            seed=res.spec.seed,
            config_digest_sha256=res.spec.config_digest_sha256,
            report=res.to_report_dict(),
        )

    def run_monte_carlo(
        self,
        tensor: NDArray[Any],
        *,
        config: MonteCarloConfig | None = None,
        target_name: str = "tensor",
    ) -> MonteCarloSummary:
        """Execute reversible Monte Carlo bit-flip trials over a host NumPy tensor."""
        return run_tensor_monte_carlo(tensor, config=config, target_name=target_name)

    def replay(
        self,
        bundle_or_path: ReplayBundle | str | Path,
        *,
        model_adapter: BaseModelAdapter | None = None,
        model_inputs: Any = None,
        target_array: NDArray[Any] | None = None,
    ) -> ReplayVerificationResult:
        """Re-execute a saved replay bundle and verify deterministic equivalence."""
        return replay_campaign(
            bundle_or_path,
            model_adapter=model_adapter,
            model_inputs=model_inputs,
            target_array=target_array,
        )

    def diff(
        self,
        baseline: ReportInput,
        candidate: ReportInput,
        *,
        thresholds: RegressionThresholds | None = None,
    ) -> ReportDiffResult:
        """Compute cross-run latency, stress, and ML sensitivity regression diffs."""
        return diff_reports(baseline, candidate, thresholds=thresholds)

    def diff_request(self, req: DiffRequest | Mapping[str, Any]) -> DiffResponse:
        """Execute a ``DiffRequest`` payload and return ``DiffResponse``."""
        parsed = req if isinstance(req, DiffRequest) else DiffRequest.from_dict(req)
        thresholds = RegressionThresholds(**parsed.thresholds) if parsed.thresholds else None
        result = diff_reports(
            parsed.baseline_report, parsed.candidate_report, thresholds=thresholds
        )
        deltas_list = [
            {
                "category": d.category,
                "target": d.target,
                "metric": d.metric,
                "baseline_value": d.baseline_value,
                "candidate_value": d.candidate_value,
                "abs_delta": d.abs_delta,
                "rel_delta": d.rel_delta,
                "regressed": d.regressed,
                "improved": d.improved,
                "note": d.note,
            }
            for d in result.deltas
        ]
        return DiffResponse(
            baseline_run_id=result.baseline_run_id,
            candidate_run_id=result.candidate_run_id,
            passed=result.passed,
            regressions_count=len(result.regressions),
            improvements_count=len(result.improvements),
            deltas=deltas_list,
            markdown=format_diff_markdown(result),
        )

    def export_report(
        self,
        report: ReportInput,
        out_path: str | Path | None = None,
        *,
        fmt: str = "json",
        diff: ReportDiffResult | None = None,
    ) -> str:
        """Render or write a report in ``json``, ``csv``, ``markdown``, or ``prometheus``."""
        kind = fmt.strip().lower()
        if kind == "json":
            if out_path is None:
                return self._render_json(report)
            export_json(report, out_path)
            return Path(out_path).read_text(encoding="utf-8")
        if kind == "csv":
            if out_path is None:
                raise KsharValidationError("CSV export requires out_path")
            export_csv_summary(report, out_path)
            return Path(out_path).read_text(encoding="utf-8")
        if kind in ("markdown", "md"):
            return export_markdown_summary(report, out_path, diff=diff)
        if kind in ("prometheus", "prom"):
            prom = export_prometheus_metrics(report)
            if out_path is not None:
                dest = Path(out_path)
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_text(prom, encoding="utf-8")
            return prom
        raise KsharValidationError(
            f"Unsupported export format '{fmt}'; expected json, csv, markdown, or prometheus"
        )

    @staticmethod
    def _render_json(report: ReportInput) -> str:
        from kshar.analytics import normalize_report_input

        return json.dumps(normalize_report_input(report), indent=2, sort_keys=True) + "\n"

    def discover_plugins(self, search_dirs: Sequence[Path]) -> PluginListResponse:
        """Discover and register plugins from ``search_dirs`` returning current inventory."""
        self._plugin_manager.discover_and_load(search_dirs)
        return self.list_plugins()

    def list_plugins(self) -> PluginListResponse:
        """Return currently registered native and Python plugins."""
        items = [
            {
                "plugin_id": info.plugin_id,
                "name": info.name,
                "version": info.version,
                "author": info.author,
                "kind": info.kind,
                "runtime": info.runtime,
                "source_path": str(info.source_path) if info.source_path else None,
            }
            for info in self._plugin_manager.list_plugins()
        ]
        return PluginListResponse(plugins=items)

    def invoke_plugin(self, req: PluginInvokeRequest | Mapping[str, Any]) -> PluginInvokeResponse:
        """Invoke a registered fault, stress, or metric plugin through ``PluginManager``."""
        parsed = (
            req if isinstance(req, PluginInvokeRequest) else PluginInvokeRequest.from_dict(req)
        )
        np_dtype = np.dtype(parsed.tensor_dtype)
        total = int(np.prod(parsed.tensor_shape))

        if parsed.kind == "fault_model":
            buf = np.linspace(1.0, 16.0, total, dtype=np_dtype).reshape(parsed.tensor_shape)
            res = self._plugin_manager.execute_fault(
                parsed.plugin_id,
                buf,
                seed=parsed.seed,
                intensity=parsed.intensity,
                params=parsed.params,
            )
        elif parsed.kind == "stress_kernel":
            res = self._plugin_manager.execute_stress(
                parsed.plugin_id,
                threads=parsed.threads,
                duration_ms=parsed.duration_ms,
                max_iterations=parsed.max_iterations,
                seed=parsed.seed,
                params=parsed.params,
            )
        elif parsed.kind == "metric_probe":
            base = np.linspace(1.0, 16.0, total, dtype=np_dtype).reshape(parsed.tensor_shape)
            pert = base.copy()
            pert.flat[0] = pert.flat[0] * 1.05
            res = self._plugin_manager.execute_metric(
                parsed.plugin_id,
                base,
                pert,
                seed=parsed.seed,
                params=parsed.params,
            )
        else:
            raise KsharValidationError(
                "invoke_plugin supports fault_model, stress_kernel, or metric_probe "
                f"(got '{parsed.kind}')"
            )

        return PluginInvokeResponse(
            plugin_id=res.plugin_id,
            kind=res.kind,
            runtime=res.runtime,
            ops_completed=res.ops_completed,
            bytes_touched=res.bytes_touched,
            elapsed_ns=res.elapsed_ns,
            digest=res.digest,
            metric_value=res.metric_value,
            details=res.details,
        )


def connect(
    config: KsharConfig | None = None,
    *,
    plugin_dirs: Sequence[Path] | None = None,
) -> KsharClient:
    """Create a configured ``KsharClient`` SDK session."""
    return KsharClient(config=config, plugin_dirs=plugin_dirs)
