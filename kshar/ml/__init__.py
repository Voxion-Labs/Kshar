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

__all__ = [
    "BaseModelAdapter",
    "InjectionOutcome",
    "NumericalDriftReport",
    "NumpyForwardFn",
    "NumpyModelAdapter",
    "TensorAnomalyStats",
    "TensorTargetSpec",
    "compute_jensen_shannon_divergence",
    "compute_numerical_drift",
    "compute_softmax_kl_divergence",
    "compute_topk_flip_rate",
    "compute_ulp_distance",
    "inject_host_buffer",
    "inspect_tensor_anomalies",
    "normalize_bit_region",
    "stable_log_softmax",
]
