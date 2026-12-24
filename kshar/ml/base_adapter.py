# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Framework-agnostic ML model adapter contract and C++20 fault-injection dispatch."""

from __future__ import annotations

from abc import ABC, abstractmethod
from dataclasses import dataclass
from types import ModuleType
from typing import Any

from numpy.typing import NDArray

from kshar import require_core
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharBufferError, KsharValidationError
from kshar.ml.metrics import NumericalDriftReport, compute_numerical_drift


@dataclass(frozen=True, slots=True)
class TensorTargetSpec:
    """Metadata describing an injectable parameter, activation, or input tensor."""

    name: str
    shape: tuple[int, ...]
    dtype: str
    numel: int
    writable: bool = True


@dataclass(frozen=True, slots=True)
class InjectionOutcome:
    """Structured telemetry returned after executing one tensor fault injection."""

    target_name: str
    dtype: str
    total_elements: int
    elements_mutated: int
    bits_flipped: int
    nan_inf_induced: int
    subnormals_induced: int
    elapsed_ns: int
    seed: int


def normalize_bit_region(core: ModuleType, region: Any) -> Any:
    """Resolve a BitRegion enum or lowercase string alias into ``kshar._core.BitRegion``."""
    bit_region_enum = core.BitRegion
    if isinstance(region, bit_region_enum):
        return region
    if not isinstance(region, str):
        raise KsharValidationError(
            f"region must be a BitRegion enum or string name, got {type(region).__name__}"
        )

    mapping: dict[str, Any] = {
        "any": bit_region_enum.ANY,
        "sign": bit_region_enum.SIGN,
        "exponent": bit_region_enum.EXPONENT,
        "mantissa": bit_region_enum.MANTISSA,
        "exponent_msb": bit_region_enum.EXPONENT_MSB,
        "mantissa_msb": bit_region_enum.MANTISSA_MSB,
        "explicit_bit": bit_region_enum.EXPLICIT_BIT,
    }
    key = region.strip().lower()
    if key not in mapping:
        valid = ", ".join(sorted(mapping.keys()))
        raise KsharValidationError(f"Unknown bit region '{region}'; expected one of: {valid}")
    return mapping[key]


def inject_host_buffer(
    buffer: NDArray[Any],
    *,
    target_name: str,
    region: Any = "any",
    explicit_bit_index: int = 0,
    bits_per_element: int = 1,
    injection_rate: float = 0.0,
    target_count: int = 0,
    seed: int = DEFAULT_SEED,
) -> InjectionOutcome:
    """Execute zero-copy C++20 IEEE-754/integer bit-flip injection onto a host NumPy array."""
    if not buffer.flags.writeable:
        raise KsharBufferError(f"Target tensor '{target_name}' buffer is read-only")
    if explicit_bit_index < 0 or explicit_bit_index > 63:
        raise KsharValidationError("explicit_bit_index must be in [0, 63]")
    if bits_per_element < 1 or bits_per_element > 64:
        raise KsharValidationError("bits_per_element must be in [1, 64]")
    if injection_rate < 0.0 or injection_rate > 1.0:
        raise KsharValidationError("injection_rate must be in [0.0, 1.0]")
    if target_count < 0:
        raise KsharValidationError("target_count must be >= 0")
    if seed < 0 or seed >= (1 << 64):
        raise KsharValidationError("seed must fit in unsigned 64-bit integer [0, 2^64)")

    core = require_core()
    resolved_region = normalize_bit_region(core, region)
    spec = core.BitFlipSpec(
        region=resolved_region,
        explicit_bit_index=explicit_bit_index,
        bits_per_element=bits_per_element,
        injection_rate=injection_rate,
        target_count=target_count,
    )
    rng = core.DeterministicRng(seed)
    report = core.inject_tensor_bitflips(buffer, spec, rng)

    status = report.status
    if status != core.StatusCode.OK:
        msg = str(core.status_message(status))
        if status in (
            core.StatusCode.READ_ONLY_BUFFER,
            core.StatusCode.INVALID_STRIDE,
            core.StatusCode.ALIGNMENT_ERROR,
            core.StatusCode.UNSUPPORTED_DTYPE,
        ):
            raise KsharBufferError(f"Fault injection failed on '{target_name}': {msg}")
        raise KsharValidationError(f"Fault injection failed on '{target_name}': {msg}")

    return InjectionOutcome(
        target_name=target_name,
        dtype=str(buffer.dtype),
        total_elements=int(report.total_elements),
        elements_mutated=int(report.elements_mutated),
        bits_flipped=int(report.bits_flipped),
        nan_inf_induced=int(report.nan_inf_induced),
        subnormals_induced=int(report.subnormals_induced),
        elapsed_ns=int(report.elapsed_ns),
        seed=seed,
    )


class BaseModelAdapter(ABC):
    """Abstract interface shared by NumPy, PyTorch, and ONNX resilience adapters."""

    def __init__(self, *, default_seed: int = DEFAULT_SEED) -> None:
        if default_seed < 0 or default_seed >= (1 << 64):
            raise KsharValidationError("default_seed must fit in unsigned 64-bit integer [0, 2^64)")
        self._default_seed = default_seed

    @property
    def default_seed(self) -> int:
        """Default 64-bit deterministic campaign seed for this adapter."""
        return self._default_seed

    @property
    @abstractmethod
    def backend_name(self) -> str:
        """Identifier of the underlying numerical runtime (e.g., ``numpy``, ``torch``)."""

    @abstractmethod
    def list_targets(self) -> tuple[TensorTargetSpec, ...]:
        """Enumerate all fault-injectable parameters, buffers, or activation tensors."""

    @abstractmethod
    def get_target_array(self, target_name: str) -> NDArray[Any]:
        """Return a host NumPy copy of the named tensor's current state."""

    @abstractmethod
    def forward(self, inputs: Any) -> NDArray[Any]:
        """Run model inference on ``inputs`` and return a host NumPy output array."""

    @abstractmethod
    def inject_bitflips(
        self,
        target_name: str,
        *,
        region: Any = "any",
        explicit_bit_index: int = 0,
        bits_per_element: int = 1,
        injection_rate: float = 0.0,
        target_count: int = 0,
        seed: int | None = None,
    ) -> InjectionOutcome:
        """Inject bit-flips into ``target_name`` without changing its restored baseline snapshot."""

    @abstractmethod
    def restore_target(self, target_name: str) -> None:
        """Restore ``target_name`` back to its clean pre-injection snapshot."""

    @abstractmethod
    def restore_all(self) -> None:
        """Restore every registered target tensor back to its clean baseline snapshot."""

    def evaluate_fault(
        self,
        inputs: Any,
        target_name: str,
        *,
        region: Any = "any",
        explicit_bit_index: int = 0,
        bits_per_element: int = 1,
        injection_rate: float = 0.0,
        target_count: int = 0,
        seed: int | None = None,
        baseline_output: NDArray[Any] | None = None,
    ) -> tuple[InjectionOutcome, NumericalDriftReport]:
        """Inject one reversible fault on ``target_name`` and measure output drift."""
        ref = baseline_output if baseline_output is not None else self.forward(inputs)
        try:
            outcome = self.inject_bitflips(
                target_name,
                region=region,
                explicit_bit_index=explicit_bit_index,
                bits_per_element=bits_per_element,
                injection_rate=injection_rate,
                target_count=target_count,
                seed=seed,
            )
            perturbed = self.forward(inputs)
            drift = compute_numerical_drift(ref, perturbed)
            return outcome, drift
        finally:
            self.restore_target(target_name)

    def __enter__(self) -> BaseModelAdapter:
        return self

    def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        self.restore_all()
