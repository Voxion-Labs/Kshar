# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Pure-NumPy model adapter with snapshot/restore semantics and zero-copy C++ fault injection."""

from __future__ import annotations

from collections.abc import Callable, Mapping
from typing import Any

import numpy as np
from numpy.typing import ArrayLike, NDArray

from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharBufferError, KsharValidationError
from kshar.ml.base_adapter import (
    BaseModelAdapter,
    InjectionOutcome,
    TensorTargetSpec,
    inject_host_buffer,
)
from kshar.ml.metrics import NumericalDriftReport, compute_numerical_drift

NumpyForwardFn = Callable[[Mapping[str, NDArray[Any]], Any], ArrayLike]


class NumpyModelAdapter(BaseModelAdapter):
    """Numerical resilience adapter for NumPy parameter dictionaries and forward callables."""

    def __init__(
        self,
        params: Mapping[str, ArrayLike],
        forward_fn: NumpyForwardFn,
        *,
        default_seed: int = DEFAULT_SEED,
        copy_inputs: bool = False,
    ) -> None:
        super().__init__(default_seed=default_seed)
        if not params:
            raise KsharValidationError("NumpyModelAdapter requires at least one named parameter")

        self._forward_fn = forward_fn
        self._params: dict[str, NDArray[Any]] = {}
        self._snapshots: dict[str, NDArray[Any]] = {}

        for raw_name, raw_val in params.items():
            name = raw_name.strip()
            if not name:
                raise KsharValidationError("Parameter target names must be non-empty strings")
            if name in self._params:
                raise KsharValidationError(f"Duplicate target name '{name}'")

            arr = np.array(raw_val, copy=True) if copy_inputs else np.asarray(raw_val)
            if not isinstance(arr, np.ndarray):
                raise KsharValidationError(f"Target '{name}' did not convert to numpy.ndarray")
            if arr.ndim > 8:
                raise KsharValidationError(
                    f"Target '{name}' exceeds maximum supported tensor rank 8 (got {arr.ndim})"
                )
            if not arr.flags.writeable:
                raise KsharBufferError(
                    f"Target '{name}' is read-only; pass a writable array or set copy_inputs=True"
                )

            self._params[name] = arr
            self._snapshots[name] = arr.copy()

    @property
    def backend_name(self) -> str:
        return "numpy"

    def _require_target(self, target_name: str) -> NDArray[Any]:
        arr = self._params.get(target_name)
        if arr is None:
            known = ", ".join(sorted(self._params.keys()))
            raise KsharValidationError(f"Unknown target '{target_name}'; available: {known}")
        return arr

    def list_targets(self) -> tuple[TensorTargetSpec, ...]:
        return tuple(
            TensorTargetSpec(
                name=name,
                shape=tuple(int(d) for d in arr.shape),
                dtype=str(arr.dtype),
                numel=int(arr.size),
                writable=bool(arr.flags.writeable),
            )
            for name, arr in self._params.items()
        )

    def get_target_array(self, target_name: str) -> NDArray[Any]:
        return self._require_target(target_name).copy()

    def forward(self, inputs: Any) -> NDArray[Any]:
        raw_out = self._forward_fn(self._params, inputs)
        return np.asarray(raw_out).copy()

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
        buf = self._require_target(target_name)
        effective_seed = self._default_seed if seed is None else seed
        return inject_host_buffer(
            buf,
            target_name=target_name,
            region=region,
            explicit_bit_index=explicit_bit_index,
            bits_per_element=bits_per_element,
            injection_rate=injection_rate,
            target_count=target_count,
            seed=effective_seed,
        )

    def restore_target(self, target_name: str) -> None:
        buf = self._require_target(target_name)
        snap = self._snapshots[target_name]
        np.copyto(buf, snap)

    def restore_all(self) -> None:
        for name, buf in self._params.items():
            np.copyto(buf, self._snapshots[name])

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
        """Inject a single reversible fault on ``target_name`` and measure output drift."""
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
