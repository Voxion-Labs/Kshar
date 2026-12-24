# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""ONNX Runtime adapter supporting input-tensor and optional ONNX initializer fault injection."""

from __future__ import annotations

import importlib
from collections.abc import Mapping, Sequence
from pathlib import Path
from types import ModuleType
from typing import Any

import numpy as np
from numpy.typing import ArrayLike, NDArray

from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharBufferError, KsharConfigError, KsharValidationError
from kshar.ml.base_adapter import (
    BaseModelAdapter,
    InjectionOutcome,
    TensorTargetSpec,
    inject_host_buffer,
)


def _require_onnxruntime() -> ModuleType:
    try:
        return importlib.import_module("onnxruntime")
    except ImportError as exc:
        raise KsharConfigError(
            "Optional dependency 'onnxruntime' is not installed. "
            "Install with: pip install kshar[ml]"
        ) from exc


def _require_onnx() -> ModuleType:
    try:
        return importlib.import_module("onnx")
    except ImportError as exc:
        raise KsharConfigError(
            "Mutating ONNX graph initializers requires the optional 'onnx' package."
        ) from exc


class OnnxModelAdapter(BaseModelAdapter):
    """Resilience adapter for ``onnxruntime.InferenceSession`` models.

    Always supports zero-copy fault injection on registered mutable input feed
    tensors. When constructed from a ``.onnx`` model path with
    ``mutate_initializers=True`` (and ``onnx`` installed), also exposes graph
    initializers as targets and lazily rebuilds the ORT session after mutations.
    """

    def __init__(
        self,
        session_or_path: Any,
        input_tensors: Mapping[str, ArrayLike] | None = None,
        *,
        providers: Sequence[str] = ("CPUExecutionProvider",),
        output_names: Sequence[str] | None = None,
        output_index: int = 0,
        mutate_initializers: bool = False,
        default_seed: int = DEFAULT_SEED,
    ) -> None:
        super().__init__(default_seed=default_seed)
        if output_index < 0:
            raise KsharValidationError("output_index must be >= 0")

        self._ort = _require_onnxruntime()
        self._providers = tuple(providers)
        self._output_names = list(output_names) if output_names is not None else None
        self._output_index = output_index

        self._onnx: Any = None
        self._onnx_nb: Any = None
        self._model_proto: Any = None
        self._initializer_protos: dict[str, Any] = {}
        self._dirty_initializers: set[str] = set()

        if isinstance(session_or_path, (str, Path)):
            model_path = Path(session_or_path)
            if not model_path.is_file():
                raise KsharValidationError(f"ONNX model file not found: {model_path}")
            self._session = self._ort.InferenceSession(str(model_path), providers=self._providers)
            if mutate_initializers:
                self._load_initializers(model_path)
        else:
            if not hasattr(session_or_path, "run") or not hasattr(session_or_path, "get_inputs"):
                raise KsharValidationError(
                    "session_or_path must be a model file path or onnxruntime.InferenceSession"
                )
            if mutate_initializers:
                raise KsharValidationError(
                    "mutate_initializers=True requires a file path to the .onnx model"
                )
            self._session = session_or_path

        self._targets: dict[str, NDArray[Any]] = {}
        self._snapshots: dict[str, NDArray[Any]] = {}
        self._input_keys: set[str] = set()

        if input_tensors:
            for raw_name, raw_arr in input_tensors.items():
                name = str(raw_name).strip()
                if not name:
                    raise KsharValidationError("Input target names must be non-empty")
                arr = np.array(raw_arr, copy=True)
                if arr.ndim > 8:
                    raise KsharValidationError(f"Input '{name}' exceeds max tensor rank 8")
                if not arr.flags.writeable:
                    raise KsharBufferError(f"Input '{name}' must be writable")
                self._targets[name] = arr
                self._snapshots[name] = arr.copy()
                self._input_keys.add(name)

        if self._model_proto is not None:
            for init_name, proto in self._initializer_protos.items():
                arr = np.array(self._onnx_nb.to_array(proto), copy=True)
                if arr.ndim <= 8 and np.issubdtype(arr.dtype, np.floating):
                    target_key = (
                        init_name if init_name not in self._targets else f"init.{init_name}"
                    )
                    self._targets[target_key] = arr
                    self._snapshots[target_key] = arr.copy()
                    if target_key != init_name:
                        self._initializer_protos[target_key] = proto

        if not self._targets:
            raise KsharValidationError(
                "OnnxModelAdapter has no injectable targets; supply input_tensors or enable "
                "mutate_initializers=True with a valid .onnx path"
            )

    def _load_initializers(self, model_path: Path) -> None:
        self._onnx = _require_onnx()
        self._onnx_nb = importlib.import_module("onnx.numpy_helper")
        self._model_proto = self._onnx.load(str(model_path))
        for initializer in self._model_proto.graph.initializer:
            self._initializer_protos[str(initializer.name)] = initializer

    @property
    def backend_name(self) -> str:
        return "onnxruntime"

    def _require_target(self, target_name: str) -> NDArray[Any]:
        arr = self._targets.get(target_name)
        if arr is None:
            known = ", ".join(sorted(self._targets.keys()))
            raise KsharValidationError(f"Unknown target '{target_name}'; available: {known}")
        return arr

    def _sync_session_if_dirty(self) -> None:
        if not self._dirty_initializers or self._model_proto is None:
            return
        for name in self._dirty_initializers:
            proto = self._initializer_protos[name]
            updated = self._onnx_nb.from_array(self._targets[name], name=proto.name)
            proto.CopyFrom(updated)
        self._session = self._ort.InferenceSession(
            self._model_proto.SerializeToString(),
            providers=self._providers,
        )
        self._dirty_initializers.clear()

    def list_targets(self) -> tuple[TensorTargetSpec, ...]:
        return tuple(
            TensorTargetSpec(
                name=name,
                shape=tuple(int(d) for d in arr.shape),
                dtype=str(arr.dtype),
                numel=int(arr.size),
                writable=bool(arr.flags.writeable),
            )
            for name, arr in self._targets.items()
        )

    def get_target_array(self, target_name: str) -> NDArray[Any]:
        return self._require_target(target_name).copy()

    def forward(self, inputs: Any = None) -> NDArray[Any]:
        self._sync_session_if_dirty()

        feed: dict[str, NDArray[Any]] = {name: self._targets[name] for name in self._input_keys}
        if isinstance(inputs, Mapping):
            for k, v in inputs.items():
                feed[str(k)] = np.asarray(v)
        elif inputs is not None:
            session_inputs = self._session.get_inputs()
            if not session_inputs:
                raise KsharValidationError("ONNX session declares no inputs")
            first_name = str(session_inputs[0].name)
            feed[first_name] = np.asarray(inputs)

        outputs = self._session.run(self._output_names, feed)
        if not outputs or self._output_index >= len(outputs):
            raise KsharValidationError(
                f"ONNX output_index={self._output_index} out of range ({len(outputs)} outputs)"
            )
        return np.asarray(outputs[self._output_index]).copy()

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
        outcome = inject_host_buffer(
            buf,
            target_name=target_name,
            region=region,
            explicit_bit_index=explicit_bit_index,
            bits_per_element=bits_per_element,
            injection_rate=injection_rate,
            target_count=target_count,
            seed=effective_seed,
        )
        if target_name in self._initializer_protos:
            self._dirty_initializers.add(target_name)
        return outcome

    def restore_target(self, target_name: str) -> None:
        buf = self._require_target(target_name)
        np.copyto(buf, self._snapshots[target_name])
        if target_name in self._initializer_protos:
            self._dirty_initializers.add(target_name)

    def restore_all(self) -> None:
        for name, buf in self._targets.items():
            np.copyto(buf, self._snapshots[name])
            if name in self._initializer_protos:
                self._dirty_initializers.add(name)
