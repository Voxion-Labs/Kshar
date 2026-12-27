# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Typed request, response, and telemetry schemas for Kshar's SDK and HTTP API."""

from __future__ import annotations

import json
import math
from collections.abc import Mapping
from dataclasses import dataclass, field
from typing import Any

from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError

VALID_STRESS_KINDS = frozenset(
    {
        "false_sharing",
        "lock_contention",
        "cache_ladder",
        "branch_misprediction",
        "simd_throughput",
        "tlb_pressure",
        "memory_bandwidth",
    }
)
VALID_BIT_REGIONS = frozenset(
    {"any", "sign", "exponent", "mantissa", "exponent_msb", "mantissa_msb", "explicit_bit"}
)
VALID_DTYPES = frozenset(
    {
        "float64",
        "float32",
        "float16",
        "bfloat16",
        "int32",
        "int16",
        "int8",
        "uint8",
    }
)


def sanitize_json_value(value: Any) -> Any:
    """Recursively normalize floats and dataclasses for RFC 8259 JSON output."""
    if isinstance(value, float):
        return value if math.isfinite(value) else None
    dc_fields = getattr(value, "__dataclass_fields__", None)
    if isinstance(dc_fields, Mapping):
        return {str(name): sanitize_json_value(getattr(value, str(name))) for name in dc_fields}
    if isinstance(value, Mapping):
        return {str(k): sanitize_json_value(v) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [sanitize_json_value(v) for v in value]
    return value


class ApiSchemaMixin:
    """Shared deterministic JSON serialization mixin for API schema dataclasses."""

    def to_dict(self) -> dict[str, Any]:
        """Serialize dataclass fields into an RFC 8259-safe JSON dictionary."""
        dc_fields = getattr(self, "__dataclass_fields__", None)
        if not isinstance(dc_fields, Mapping):
            return {}
        return {str(name): sanitize_json_value(getattr(self, str(name))) for name in dc_fields}

    def to_json(self, *, indent: int | None = None) -> str:
        """Serialize dataclass fields into JSON text."""
        return json.dumps(self.to_dict(), indent=indent, sort_keys=True)


@dataclass(frozen=True, slots=True)
class ErrorResponse(ApiSchemaMixin):
    """Structured error envelope returned by the Kshar API."""

    error: str
    code: str = "validation_error"
    details: dict[str, Any] = field(default_factory=dict)


@dataclass(frozen=True, slots=True)
class HealthStatusResponse(ApiSchemaMixin):
    """Liveness and native-core readiness payload for ``GET /health``."""

    status: str
    kshar_version: str
    core_available: bool
    core_abi_version: int
    uptime_sec: float


@dataclass(frozen=True, slots=True)
class SystemInfoResponse(ApiSchemaMixin):
    """Host CPU, cache topology, ISA capabilities, and live sensor telemetry."""

    kshar_version: str
    core_build_version: str
    core_abi_version: int
    os: str
    arch: str
    logical_cores: int
    physical_cores: int
    numa_nodes: int
    page_size_bytes: int
    cache_line_bytes: int
    total_ram_bytes: int
    l1d_bytes: int
    l2_bytes: int
    l3_bytes: int
    has_avx2: bool
    has_neon: bool
    process_rss_bytes: int
    cpu_temp_celsius: float
    cpu_freq_mhz: float


@dataclass(frozen=True, slots=True)
class FaultRequest(ApiSchemaMixin):
    """Validated request specification for tensor fault-injection execution."""

    shape: tuple[int, ...] = (1024,)
    dtype: str = "float32"
    region: str = "exponent"
    explicit_bit_index: int = 0
    bits_per_element: int = 1
    injection_rate: float = 0.0
    target_count: int = 1
    seed: int = DEFAULT_SEED
    values: tuple[float | int, ...] | None = None

    def __post_init__(self) -> None:
        if not self.shape or len(self.shape) > 8 or any(d <= 0 for d in self.shape):
            raise KsharValidationError("shape must have 1..8 strictly positive dimensions")
        if self.dtype not in VALID_DTYPES:
            raise KsharValidationError(f"Unsupported dtype '{self.dtype}'")
        if self.region.lower() not in VALID_BIT_REGIONS:
            raise KsharValidationError(f"Unsupported bit region '{self.region}'")
        if self.explicit_bit_index < 0 or self.explicit_bit_index > 63:
            raise KsharValidationError("explicit_bit_index must be in [0, 63]")
        if self.bits_per_element < 1 or self.bits_per_element > 64:
            raise KsharValidationError("bits_per_element must be in [1, 64]")
        if self.injection_rate < 0.0 or self.injection_rate > 1.0:
            raise KsharValidationError("injection_rate must be in [0.0, 1.0]")
        if self.target_count < 0:
            raise KsharValidationError("target_count must be >= 0")
        if self.seed < 0 or self.seed >= (1 << 64):
            raise KsharValidationError("seed must fit in uint64 [0, 2^64)")
        if self.values is not None and len(self.values) != math.prod(self.shape):
            raise KsharValidationError("values length must equal product of shape dimensions")

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> FaultRequest:
        """Parse and validate a ``FaultRequest`` from an untrusted JSON mapping."""
        raw_shape = data.get("shape", [1024])
        if not isinstance(raw_shape, (list, tuple)):
            raise KsharValidationError("shape must be a list of integers")
        raw_values = data.get("values")
        if isinstance(raw_values, (list, tuple)):
            parsed_vals: tuple[float | int, ...] | None = tuple(
                v if isinstance(v, int) and not isinstance(v, bool) else float(v)
                for v in raw_values
            )
        else:
            parsed_vals = None
        return cls(
            shape=tuple(int(d) for d in raw_shape),
            dtype=str(data.get("dtype", "float32")),
            region=str(data.get("region", "exponent")),
            explicit_bit_index=int(data.get("explicit_bit_index", 0)),
            bits_per_element=int(data.get("bits_per_element", 1)),
            injection_rate=float(data.get("injection_rate", 0.0)),
            target_count=int(data.get("target_count", 1)),
            seed=int(data.get("seed", DEFAULT_SEED)),
            values=parsed_vals,
        )


@dataclass(frozen=True, slots=True)
class FaultResponse(ApiSchemaMixin):
    """Structured telemetry returned after executing a ``FaultRequest``."""

    status: str
    dtype: str
    total_elements: int
    elements_mutated: int
    bits_flipped: int
    nan_inf_induced: int
    subnormals_induced: int
    elapsed_ns: int
    seed: int
    relative_l2: float | None
    max_ulp_distance: int
    digest_u64: int


@dataclass(frozen=True, slots=True)
class StressRequest(ApiSchemaMixin):
    """Validated request specification for executing a hardware-stress microbenchmark."""

    kind: str = "simd_throughput"
    threads: int = 2
    duration_ms: int = 25
    max_iterations: int = 4096
    seed: int = DEFAULT_SEED
    pin_threads: bool = False
    params: dict[str, Any] = field(default_factory=dict)

    def __post_init__(self) -> None:
        if self.kind not in VALID_STRESS_KINDS:
            raise KsharValidationError(f"Unsupported stress kind '{self.kind}'")
        if self.threads < 1 or self.threads > 4096:
            raise KsharValidationError("threads must be in [1, 4096]")
        if self.duration_ms < 0 or self.duration_ms > 3_600_000:
            raise KsharValidationError("duration_ms must be in [0, 3600000]")
        if self.max_iterations < 0:
            raise KsharValidationError("max_iterations must be >= 0")
        if self.duration_ms == 0 and self.max_iterations == 0:
            raise KsharValidationError("Either duration_ms > 0 or max_iterations > 0 is required")
        if self.seed < 0 or self.seed >= (1 << 64):
            raise KsharValidationError("seed must fit in uint64 [0, 2^64)")

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> StressRequest:
        """Parse and validate a ``StressRequest`` from an untrusted JSON mapping."""
        raw_params = data.get("params", {})
        if not isinstance(raw_params, Mapping):
            raise KsharValidationError("params must be an object")
        return cls(
            kind=str(data.get("kind", "simd_throughput")),
            threads=int(data.get("threads", 2)),
            duration_ms=int(data.get("duration_ms", 25)),
            max_iterations=int(data.get("max_iterations", 4096)),
            seed=int(data.get("seed", DEFAULT_SEED)),
            pin_threads=bool(data.get("pin_threads", False)),
            params=dict(raw_params),
        )


@dataclass(frozen=True, slots=True)
class StressResponse(ApiSchemaMixin):
    """Structured telemetry returned after executing a ``StressRequest``."""

    kind: str
    threads_used: int
    total_ops: int
    elapsed_ns: int
    ops_per_sec: float
    ns_per_op: float
    bytes_transferred: int
    gib_per_sec: float
    checksum: int
    aborted_by_watchdog: bool


@dataclass(frozen=True, slots=True)
class CampaignRunRequest(ApiSchemaMixin):
    """Request to run a validated inline campaign payload or named built-in profile."""

    campaign: dict[str, Any] | None = None
    profile_name: str | None = None
    seed_override: int | None = None

    def __post_init__(self) -> None:
        if (self.campaign is None) == (self.profile_name is None):
            raise KsharValidationError("Specify exactly one of 'campaign' or 'profile_name'")
        if self.seed_override is not None and (
            self.seed_override < 0 or self.seed_override >= (1 << 64)
        ):
            raise KsharValidationError("seed_override must fit in uint64 [0, 2^64)")

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> CampaignRunRequest:
        """Parse and validate a ``CampaignRunRequest`` from a JSON mapping."""
        raw_camp = data.get("campaign")
        if raw_camp is not None and not isinstance(raw_camp, Mapping):
            raise KsharValidationError("campaign must be an object")
        raw_prof = data.get("profile_name")
        raw_seed = data.get("seed_override")
        return cls(
            campaign=dict(raw_camp) if raw_camp is not None else None,
            profile_name=str(raw_prof) if raw_prof is not None else None,
            seed_override=int(raw_seed) if raw_seed is not None else None,
        )


@dataclass(frozen=True, slots=True)
class CampaignRunResponse(ApiSchemaMixin):
    """Serialized campaign execution summary and schema-validated report payload."""

    run_id: str
    campaign_id: str
    status: str
    created_utc: str
    duration_ms: float
    seed: int
    config_digest_sha256: str
    report: dict[str, Any]


@dataclass(frozen=True, slots=True)
class DiffRequest(ApiSchemaMixin):
    """Request payload comparing baseline and candidate Kshar report JSON objects."""

    baseline_report: dict[str, Any]
    candidate_report: dict[str, Any]
    thresholds: dict[str, float] | None = None

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> DiffRequest:
        """Parse and validate a ``DiffRequest`` from a JSON mapping."""
        base = data.get("baseline_report")
        cand = data.get("candidate_report")
        if not isinstance(base, Mapping) or not isinstance(cand, Mapping):
            raise KsharValidationError(
                "baseline_report and candidate_report must both be JSON objects"
            )
        raw_th = data.get("thresholds")
        thresholds = (
            {str(k): float(v) for k, v in raw_th.items()}
            if isinstance(raw_th, Mapping)
            else None
        )
        return cls(
            baseline_report=dict(base),
            candidate_report=dict(cand),
            thresholds=thresholds,
        )


@dataclass(frozen=True, slots=True)
class DiffResponse(ApiSchemaMixin):
    """Regression comparison verdict returned by ``kshar.api`` diff endpoints."""

    baseline_run_id: str
    candidate_run_id: str
    passed: bool
    regressions_count: int
    improvements_count: int
    deltas: list[dict[str, Any]]
    markdown: str


@dataclass(frozen=True, slots=True)
class PluginInvokeRequest(ApiSchemaMixin):
    """Request payload invoking a registered fault, stress, or metric plugin."""

    plugin_id: str
    kind: str
    seed: int = DEFAULT_SEED
    intensity: float = 1.0
    params: dict[str, Any] = field(default_factory=dict)
    tensor_shape: tuple[int, ...] = (256,)
    tensor_dtype: str = "float32"
    threads: int = 1
    duration_ms: int = 25
    max_iterations: int = 1024

    def __post_init__(self) -> None:
        if not self.plugin_id.strip():
            raise KsharValidationError("plugin_id must be non-empty")
        if self.intensity < 0.0 or self.intensity > 1.0:
            raise KsharValidationError("intensity must be in [0.0, 1.0]")
        if self.tensor_dtype not in VALID_DTYPES:
            raise KsharValidationError(f"Unsupported tensor_dtype '{self.tensor_dtype}'")

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> PluginInvokeRequest:
        """Parse and validate a ``PluginInvokeRequest`` from a JSON mapping."""
        raw_shape = data.get("tensor_shape", [256])
        if not isinstance(raw_shape, (list, tuple)):
            raise KsharValidationError("tensor_shape must be a list of integers")
        raw_params = data.get("params", {})
        if not isinstance(raw_params, Mapping):
            raise KsharValidationError("params must be an object")
        return cls(
            plugin_id=str(data.get("plugin_id", "")),
            kind=str(data.get("kind", "fault_model")),
            seed=int(data.get("seed", DEFAULT_SEED)),
            intensity=float(data.get("intensity", 1.0)),
            params=dict(raw_params),
            tensor_shape=tuple(int(d) for d in raw_shape),
            tensor_dtype=str(data.get("tensor_dtype", "float32")),
            threads=int(data.get("threads", 1)),
            duration_ms=int(data.get("duration_ms", 25)),
            max_iterations=int(data.get("max_iterations", 1024)),
        )


@dataclass(frozen=True, slots=True)
class PluginInvokeResponse(ApiSchemaMixin):
    """Structured telemetry returned after executing a plugin via SDK or HTTP API."""

    plugin_id: str
    kind: str
    runtime: str
    ops_completed: int
    bytes_touched: int
    elapsed_ns: int
    digest: int
    metric_value: float
    details: dict[str, Any] = field(default_factory=dict)


@dataclass(frozen=True, slots=True)
class PluginListResponse(ApiSchemaMixin):
    """Inventory listing discovered or registered Kshar plugins."""

    plugins: list[dict[str, Any]]


@dataclass(frozen=True, slots=True)
class TelemetryEventPayload(ApiSchemaMixin):
    """Serialized live telemetry event frame emitted by localhost SSE/JSON streams."""

    timestamp_ns: int
    kind: str
    severity: str
    worker_id: int
    sequence_id: int
    value: float
    payload: dict[str, Any] = field(default_factory=dict)
