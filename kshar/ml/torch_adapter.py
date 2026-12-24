# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""PyTorch nn.Module adapter supporting CPU/bfloat16 zero-copy C++20 fault injection."""

from __future__ import annotations

import importlib
from collections.abc import Callable
from types import ModuleType
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import require_core
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharBufferError, KsharConfigError, KsharValidationError
from kshar.ml.base_adapter import (
    BaseModelAdapter,
    InjectionOutcome,
    TensorTargetSpec,
    inject_host_buffer,
    normalize_bit_region,
)

TorchOutputSelector = Callable[[Any], Any]


def _require_torch() -> ModuleType:
    try:
        return importlib.import_module("torch")
    except ImportError as exc:
        raise KsharConfigError(
            "Optional dependency 'torch' is not installed. Install with: pip install kshar[ml]"
        ) from exc


def _supported_torch_dtypes(torch: ModuleType) -> dict[Any, str]:
    dtypes: dict[Any, str] = {
        torch.float64: "float64",
        torch.float32: "float32",
        torch.float16: "float16",
        torch.int32: "int32",
        torch.int16: "int16",
        torch.int8: "int8",
        torch.uint8: "uint8",
    }
    bf16 = getattr(torch, "bfloat16", None)
    if bf16 is not None:
        dtypes[bf16] = "bfloat16"
    return dtypes


def _inject_cpu_dlpack_tensor(
    cpu_tensor: Any,
    *,
    target_name: str,
    dtype_label: str,
    region: Any,
    explicit_bit_index: int,
    bits_per_element: int,
    injection_rate: float,
    target_count: int,
    seed: int,
) -> InjectionOutcome:
    if explicit_bit_index < 0 or explicit_bit_index > 63:
        raise KsharValidationError("explicit_bit_index must be in [0, 63]")
    if bits_per_element < 1 or bits_per_element > 64:
        raise KsharValidationError("bits_per_element must be in [1, 64]")
    if injection_rate < 0.0 or injection_rate > 1.0:
        raise KsharValidationError("injection_rate must be in [0.0, 1.0]")
    if target_count < 0:
        raise KsharValidationError("target_count must be >= 0")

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
    report = core.inject_tensor_bitflips(cpu_tensor, spec, rng)
    if report.status != core.StatusCode.OK:
        msg = str(core.status_message(report.status))
        raise KsharBufferError(f"DLPack fault injection failed on '{target_name}': {msg}")

    return InjectionOutcome(
        target_name=target_name,
        dtype=dtype_label,
        total_elements=int(report.total_elements),
        elements_mutated=int(report.elements_mutated),
        bits_flipped=int(report.bits_flipped),
        nan_inf_induced=int(report.nan_inf_induced),
        subnormals_induced=int(report.subnormals_induced),
        elapsed_ns=int(report.elapsed_ns),
        seed=seed,
    )


def _tensor_to_numpy(tensor: Any, torch: ModuleType) -> NDArray[Any]:
    detached = tensor.detach().cpu()
    bf16 = getattr(torch, "bfloat16", None)
    if bf16 is not None and detached.dtype == bf16:
        detached = detached.to(dtype=torch.float32)
    return np.asarray(detached.numpy()).copy()


class TorchModelAdapter(BaseModelAdapter):
    """Numerical resilience adapter for ``torch.nn.Module`` models."""

    def __init__(
        self,
        model: Any,
        *,
        include_buffers: bool = False,
        force_eval: bool = True,
        output_selector: TorchOutputSelector | None = None,
        default_seed: int = DEFAULT_SEED,
    ) -> None:
        super().__init__(default_seed=default_seed)
        torch = _require_torch()
        if not hasattr(model, "named_parameters"):
            raise KsharValidationError("model must expose named_parameters() like torch.nn.Module")

        self._torch = torch
        self._model = model
        self._output_selector = output_selector
        self._dtype_names = _supported_torch_dtypes(torch)
        if force_eval and hasattr(model, "eval"):
            model.eval()

        self._targets: dict[str, Any] = {}
        self._snapshots: dict[str, Any] = {}

        with torch.no_grad():
            for raw_name, param in model.named_parameters():
                name = str(raw_name)
                if param.dtype not in self._dtype_names:
                    raise KsharValidationError(
                        f"Unsupported PyTorch parameter dtype '{param.dtype}' on '{name}'"
                    )
                if param.ndim > 8:
                    raise KsharValidationError(
                        f"Parameter '{name}' exceeds max tensor rank 8 (got {param.ndim})"
                    )
                self._targets[name] = param
                self._snapshots[name] = param.detach().clone()

            if include_buffers and hasattr(model, "named_buffers"):
                for raw_name, buf in model.named_buffers():
                    name = str(raw_name)
                    if buf.dtype not in self._dtype_names or buf.ndim > 8:
                        continue
                    key = name if name not in self._targets else f"buffer.{name}"
                    self._targets[key] = buf
                    self._snapshots[key] = buf.detach().clone()

        if not self._targets:
            raise KsharValidationError(
                "TorchModelAdapter found no injectable parameters or buffers"
            )

    @property
    def backend_name(self) -> str:
        return "torch"

    @property
    def model(self) -> Any:
        """Return the underlying wrapped ``torch.nn.Module`` instance."""
        return self._model

    def _require_target(self, target_name: str) -> Any:
        tensor = self._targets.get(target_name)
        if tensor is None:
            known = ", ".join(sorted(self._targets.keys()))
            raise KsharValidationError(f"Unknown target '{target_name}'; available: {known}")
        return tensor

    def list_targets(self) -> tuple[TensorTargetSpec, ...]:
        specs: list[TensorTargetSpec] = []
        for name, tensor in self._targets.items():
            dtype_label = self._dtype_names.get(tensor.dtype, str(tensor.dtype))
            specs.append(
                TensorTargetSpec(
                    name=name,
                    shape=tuple(int(d) for d in tensor.shape),
                    dtype=dtype_label,
                    numel=int(tensor.numel()),
                    writable=True,
                )
            )
        return tuple(specs)

    def get_target_array(self, target_name: str) -> NDArray[Any]:
        tensor = self._require_target(target_name)
        return _tensor_to_numpy(tensor, self._torch)

    def forward(self, inputs: Any) -> NDArray[Any]:
        with self._torch.no_grad():
            if isinstance(inputs, dict):
                raw_out = self._model(**inputs)
            elif isinstance(inputs, tuple):
                raw_out = self._model(*inputs)
            else:
                raw_out = self._model(inputs)

            selected = self._output_selector(raw_out) if self._output_selector else raw_out
            if isinstance(selected, (tuple, list)):
                if not selected:
                    raise KsharValidationError("Model forward returned an empty sequence output")
                selected = selected[0]

            if not hasattr(selected, "detach"):
                return np.asarray(selected).copy()
            return _tensor_to_numpy(selected, self._torch)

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
        tensor = self._require_target(target_name)
        effective_seed = self._default_seed if seed is None else seed
        dtype_label = self._dtype_names[tensor.dtype]
        bf16 = getattr(self._torch, "bfloat16", None)

        with self._torch.no_grad():
            is_cpu = str(tensor.device.type) == "cpu"
            if is_cpu:
                detached = tensor.detach()
                if bf16 is not None and detached.dtype == bf16:
                    return _inject_cpu_dlpack_tensor(
                        detached,
                        target_name=target_name,
                        dtype_label=dtype_label,
                        region=region,
                        explicit_bit_index=explicit_bit_index,
                        bits_per_element=bits_per_element,
                        injection_rate=injection_rate,
                        target_count=target_count,
                        seed=effective_seed,
                    )
                np_view = np.asarray(detached.numpy())
                return inject_host_buffer(
                    np_view,
                    target_name=target_name,
                    region=region,
                    explicit_bit_index=explicit_bit_index,
                    bits_per_element=bits_per_element,
                    injection_rate=injection_rate,
                    target_count=target_count,
                    seed=effective_seed,
                )

            cpu_copy = tensor.detach().to(device="cpu").contiguous()
            if bf16 is not None and cpu_copy.dtype == bf16:
                outcome = _inject_cpu_dlpack_tensor(
                    cpu_copy,
                    target_name=target_name,
                    dtype_label=dtype_label,
                    region=region,
                    explicit_bit_index=explicit_bit_index,
                    bits_per_element=bits_per_element,
                    injection_rate=injection_rate,
                    target_count=target_count,
                    seed=effective_seed,
                )
            else:
                outcome = inject_host_buffer(
                    np.asarray(cpu_copy.numpy()),
                    target_name=target_name,
                    region=region,
                    explicit_bit_index=explicit_bit_index,
                    bits_per_element=bits_per_element,
                    injection_rate=injection_rate,
                    target_count=target_count,
                    seed=effective_seed,
                )
            tensor.detach().copy_(cpu_copy.to(device=tensor.device))
            return outcome

    def restore_target(self, target_name: str) -> None:
        tensor = self._require_target(target_name)
        snap = self._snapshots[target_name]
        with self._torch.no_grad():
            tensor.detach().copy_(snap)

    def restore_all(self) -> None:
        with self._torch.no_grad():
            for name, tensor in self._targets.items():
                tensor.detach().copy_(self._snapshots[name])
