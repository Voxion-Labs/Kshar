# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""ML numerical adapters, divergence metrics, and sensitivity diagnostics."""

from __future__ import annotations

from kshar.ml.base_adapter import (
    BaseModelAdapter,
    InjectionOutcome,
    TensorTargetSpec,
    inject_host_buffer,
    normalize_bit_region,
)
from kshar.ml.metrics import (
    NumericalDriftReport,
    TensorAnomalyStats,
    compute_jensen_shannon_divergence,
    compute_numerical_drift,
    compute_softmax_kl_divergence,
    compute_topk_flip_rate,
    compute_ulp_distance,
    inspect_tensor_anomalies,
    stable_log_softmax,
)
from kshar.ml.numpy_adapter import NumpyForwardFn, NumpyModelAdapter
from kshar.ml.onnx_adapter import OnnxModelAdapter
from kshar.ml.sensitivity import (
    LayerSensitivityScanner,
    LayerSensitivitySummary,
    ModelSensitivityReport,
    SensitivityScanConfig,
    TrialSensitivitySample,
    derive_trial_seed,
    scan_bit_region_sensitivity,
    scan_model_sensitivity,
)
from kshar.ml.torch_adapter import TorchModelAdapter, TorchOutputSelector

__all__ = [
    "BaseModelAdapter",
    "InjectionOutcome",
    "LayerSensitivityScanner",
    "LayerSensitivitySummary",
    "ModelSensitivityReport",
    "NumericalDriftReport",
    "NumpyForwardFn",
    "NumpyModelAdapter",
    "OnnxModelAdapter",
    "SensitivityScanConfig",
    "TensorAnomalyStats",
    "TensorTargetSpec",
    "TorchModelAdapter",
    "TorchOutputSelector",
    "TrialSensitivitySample",
    "compute_jensen_shannon_divergence",
    "compute_numerical_drift",
    "compute_softmax_kl_divergence",
    "compute_topk_flip_rate",
    "compute_ulp_distance",
    "derive_trial_seed",
    "inject_host_buffer",
    "inspect_tensor_anomalies",
    "normalize_bit_region",
    "scan_bit_region_sensitivity",
    "scan_model_sensitivity",
    "stable_log_softmax",
]
