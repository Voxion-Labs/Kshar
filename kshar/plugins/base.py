# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Base contracts, typed contexts, and execution results for Python Kshar plugins."""

from __future__ import annotations

import hashlib
from abc import ABC, abstractmethod
from collections.abc import Mapping
from dataclasses import dataclass, field
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharPluginError
from kshar.ml.base_adapter import BaseModelAdapter
from kshar.plugins.manifest import VALID_PLUGIN_KINDS, validate_plugin_id, validate_plugin_semver


@dataclass(frozen=True, slots=True)
class PluginMetadata:
    """Self-describing metadata declared by a Python plugin implementation."""

    plugin_id: str
    name: str
    version: str
    author: str
    kind: str
    description: str = ""
    capabilities: tuple[str, ...] = ()

    def __post_init__(self) -> None:
        validate_plugin_id(self.plugin_id)
        validate_plugin_semver(self.version)
        if not self.name.strip() or not self.author.strip():
            raise KsharPluginError("PluginMetadata requires non-empty name and author")
        if self.kind not in VALID_PLUGIN_KINDS:
            raise KsharPluginError(f"Unsupported PluginMetadata.kind '{self.kind}'")


@dataclass(frozen=True, slots=True)
class PluginContext:
    """Immutable deterministic execution context passed to plugin callbacks."""

    seed: int = DEFAULT_SEED
    intensity: float = 1.0
    params: Mapping[str, Any] = field(default_factory=dict)
    dry_run: bool = False

    def __post_init__(self) -> None:
        if self.seed < 0 or self.seed >= (1 << 64):
            raise KsharPluginError("PluginContext.seed must fit in uint64 [0, 2^64)")
        if self.intensity < 0.0 or self.intensity > 1.0:
            raise KsharPluginError("PluginContext.intensity must be within [0.0, 1.0]")


@dataclass(frozen=True, slots=True)
class PluginExecutionResult:
    """Structured telemetry returned after executing any native or Python plugin."""

    plugin_id: str
    kind: str
    runtime: str
    ops_completed: int
    bytes_touched: int
    elapsed_ns: int
    digest: int
    metric_value: float = 0.0
    details: dict[str, Any] = field(default_factory=dict)


def compute_array_digest_u64(arr: NDArray[Any]) -> int:
    """Compute a deterministic 64-bit BLAKE2b digest over shape, dtype, and array bytes."""
    cont = np.ascontiguousarray(arr)
    hasher = hashlib.blake2b(digest_size=8)
    hasher.update(str(cont.dtype).encode("utf-8"))
    hasher.update(b":")
    hasher.update(repr(cont.shape).encode("utf-8"))
    hasher.update(b":")
    hasher.update(memoryview(cont.view(np.uint8)))
    return int.from_bytes(hasher.digest(), byteorder="little", signed=False)


class KsharPythonPlugin(ABC):
    """Abstract base class for all Python-side Kshar plugins."""

    @property
    @abstractmethod
    def metadata(self) -> PluginMetadata:
        """Return immutable metadata describing this plugin."""

    def validate_config(self, params: Mapping[str, Any]) -> None:
        """Optional hook to validate plugin-specific parameters prior to execution."""
        _ = params

    def initialize(self) -> None:
        """Optional lifecycle hook invoked once when registered with PluginManager."""
        _ = self

    def shutdown(self) -> None:
        """Optional lifecycle hook invoked when unloaded from PluginManager."""
        _ = self


class FaultModelPlugin(KsharPythonPlugin):
    """Base class for ``kind='fault_model'`` host tensor fault-injection plugins."""

    @abstractmethod
    def apply_fault(self, tensor: NDArray[Any], ctx: PluginContext) -> PluginExecutionResult:
        """Mutate host tensor memory deterministically according to ``ctx``."""


class StressKernelPlugin(KsharPythonPlugin):
    """Base class for ``kind='stress_kernel'`` microarchitectural stress plugins."""

    @abstractmethod
    def run_stress(
        self,
        *,
        threads: int,
        duration_ms: int,
        max_iterations: int,
        ctx: PluginContext,
    ) -> PluginExecutionResult:
        """Execute a bounded workload under ``ctx`` and return throughput/timing telemetry."""


class MetricProbePlugin(KsharPythonPlugin):
    """Base class for ``kind='metric_probe'`` tensor drift and invariant evaluators."""

    @abstractmethod
    def evaluate_metric(
        self,
        baseline: NDArray[Any],
        perturbed: NDArray[Any],
        ctx: PluginContext,
    ) -> PluginExecutionResult:
        """Evaluate drift between ``baseline`` and ``perturbed`` tensors."""


class MlHookPlugin(KsharPythonPlugin):
    """Base class for ``kind='ml_hook'`` adapter-level perturbation or guard plugins."""

    @abstractmethod
    def evaluate_model(
        self,
        adapter: BaseModelAdapter,
        inputs: Any,
        ctx: PluginContext,
    ) -> PluginExecutionResult:
        """Run model-level perturbation or invariant verification through ``adapter``."""
