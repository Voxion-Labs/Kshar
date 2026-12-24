# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Numerical divergence, ULP distance, and anomaly metrics for ML resilience evaluation."""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Any

import numpy as np
from numpy.typing import ArrayLike, NDArray

from kshar.exceptions import KsharValidationError

_IEEE_ULP_SPECS: dict[np.dtype[Any], tuple[type[np.unsignedinteger[Any]], int]] = {
    np.dtype(np.float16): (np.uint16, 16),
    np.dtype(np.float32): (np.uint32, 32),
    np.dtype(np.float64): (np.uint64, 64),
}

_FLOAT_FINFOS: dict[np.dtype[Any], float] = {
    np.dtype(np.float16): float(np.finfo(np.float16).smallest_normal),
    np.dtype(np.float32): float(np.finfo(np.float32).smallest_normal),
    np.dtype(np.float64): float(np.finfo(np.float64).smallest_normal),
}


@dataclass(frozen=True, slots=True)
class TensorAnomalyStats:
    """Breakdown of special, subnormal, and finite IEEE-754 states within a tensor."""

    total_elements: int
    nan_count: int
    pos_inf_count: int
    neg_inf_count: int
    finite_count: int
    subnormal_count: int
    zero_count: int
    non_finite_ratio: float


@dataclass(frozen=True, slots=True)
class NumericalDriftReport:
    """Pairwise numerical deviation summary between baseline and perturbed model outputs."""

    total_elements: int
    compared_finite: int
    l1_error: float
    l2_error: float
    rmse: float
    linf_error: float
    relative_l2: float
    cosine_similarity: float
    mean_ulp_distance: float
    max_ulp_distance: int
    baseline_anomalies: TensorAnomalyStats
    perturbed_anomalies: TensorAnomalyStats
    new_non_finite_count: int
    bit_exact: bool


def _as_ndarray(value: ArrayLike, name: str) -> NDArray[Any]:
    try:
        return np.asarray(value)
    except Exception as exc:
        raise KsharValidationError(f"Failed to convert {name} to NumPy ndarray: {exc}") from exc


def inspect_tensor_anomalies(array: ArrayLike) -> TensorAnomalyStats:
    """Inspect a tensor for NaN, positive/negative Inf, subnormals, and zeros."""
    arr = _as_ndarray(array, "array")
    total = int(arr.size)
    if total == 0:
        return TensorAnomalyStats(
            total_elements=0,
            nan_count=0,
            pos_inf_count=0,
            neg_inf_count=0,
            finite_count=0,
            subnormal_count=0,
            zero_count=0,
            non_finite_ratio=0.0,
        )

    if np.issubdtype(arr.dtype, np.floating):
        nan_count = int(np.count_nonzero(np.isnan(arr)))
        pos_inf_count = int(np.count_nonzero(np.isposinf(arr)))
        neg_inf_count = int(np.count_nonzero(np.isneginf(arr)))
        finite_mask = np.isfinite(arr)
        finite_count = int(np.count_nonzero(finite_mask))
        zero_count = int(np.count_nonzero(arr == 0))

        smallest_normal = _FLOAT_FINFOS.get(arr.dtype)
        if smallest_normal is None:
            smallest_normal = float(np.finfo(np.float64).smallest_normal)
        abs_arr = np.abs(arr)
        subnormal_mask = finite_mask & (abs_arr > 0.0) & (abs_arr < smallest_normal)
        subnormal_count = int(np.count_nonzero(subnormal_mask))
    else:
        nan_count = 0
        pos_inf_count = 0
        neg_inf_count = 0
        finite_count = total
        subnormal_count = 0
        zero_count = int(np.count_nonzero(arr == 0))

    non_finite = total - finite_count
    return TensorAnomalyStats(
        total_elements=total,
        nan_count=nan_count,
        pos_inf_count=pos_inf_count,
        neg_inf_count=neg_inf_count,
        finite_count=finite_count,
        subnormal_count=subnormal_count,
        zero_count=zero_count,
        non_finite_ratio=float(non_finite) / float(total),
    )


def compute_ulp_distance(baseline: ArrayLike, perturbed: ArrayLike) -> NDArray[np.uint64]:
    """Compute exact lexicographical IEEE-754 ULP distance between matching float tensors.

    Maps negative IEEE bit-patterns smoothly across ``-0.0`` and ``+0.0`` without
    signed 64-bit integer overflow. Non-finite elements yield ``UINT64_MAX`` when
    values differ from bit-identical states.
    """
    b_arr = _as_ndarray(baseline, "baseline")
    p_arr = _as_ndarray(perturbed, "perturbed")
    if b_arr.shape != p_arr.shape:
        raise KsharValidationError(
            f"Shape mismatch in compute_ulp_distance: {b_arr.shape} vs {p_arr.shape}"
        )
    if b_arr.dtype != p_arr.dtype:
        raise KsharValidationError(
            f"DType mismatch in compute_ulp_distance: {b_arr.dtype} vs {p_arr.dtype}"
        )
    if b_arr.dtype not in _IEEE_ULP_SPECS:
        raise KsharValidationError(
            f"Unsupported dtype {b_arr.dtype} for exact ULP distance; expected float16/32/64"
        )

    uint_type, bit_width = _IEEE_ULP_SPECS[b_arr.dtype]
    b_cont = np.ascontiguousarray(b_arr)
    p_cont = np.ascontiguousarray(p_arr)

    b_bits = b_cont.view(uint_type).astype(np.uint64)
    p_bits = p_cont.view(uint_type).astype(np.uint64)
    sign_bit = np.uint64(1 << (bit_width - 1))

    b_neg = b_bits >= sign_bit
    p_neg = p_bits >= sign_bit
    same_sign = b_neg == p_neg

    b_mag = np.where(b_neg, b_bits - sign_bit, b_bits)
    p_mag = np.where(p_neg, p_bits - sign_bit, p_bits)

    same_sign_dist = np.maximum(b_bits, p_bits) - np.minimum(b_bits, p_bits)
    opp_sign_dist = b_mag + p_mag
    dist: NDArray[np.uint64] = np.where(same_sign, same_sign_dist, opp_sign_dist).astype(
        np.uint64, copy=False
    )

    non_finite = (~np.isfinite(b_cont)) | (~np.isfinite(p_cont))
    if np.any(non_finite):
        identical_bits = b_bits == p_bits
        sentinel = np.uint64(np.iinfo(np.uint64).max)
        dist = np.where(non_finite & (~identical_bits), sentinel, dist).astype(
            np.uint64, copy=False
        )
    return dist


def compute_numerical_drift(
    baseline: ArrayLike,
    perturbed: ArrayLike,
    *,
    eps: float = 1e-12,
) -> NumericalDriftReport:
    """Compute vector norms, cosine similarity, ULP drift, and anomaly deltas."""
    if eps <= 0.0:
        raise KsharValidationError("eps must be strictly positive")

    b_arr = _as_ndarray(baseline, "baseline")
    p_arr = _as_ndarray(perturbed, "perturbed")
    if b_arr.shape != p_arr.shape:
        raise KsharValidationError(
            f"Shape mismatch in compute_numerical_drift: {b_arr.shape} vs {p_arr.shape}"
        )

    b_anom = inspect_tensor_anomalies(b_arr)
    p_anom = inspect_tensor_anomalies(p_arr)
    total = int(b_arr.size)

    if b_arr.dtype == p_arr.dtype and b_arr.dtype in _IEEE_ULP_SPECS:
        b_u = np.ascontiguousarray(b_arr).view(_IEEE_ULP_SPECS[b_arr.dtype][0])
        p_u = np.ascontiguousarray(p_arr).view(_IEEE_ULP_SPECS[p_arr.dtype][0])
        bit_exact = bool(np.array_equal(b_u, p_u))
    else:
        bit_exact = bool(
            b_arr.dtype == p_arr.dtype and np.array_equal(b_arr, p_arr, equal_nan=True)
        )

    if total == 0:
        return NumericalDriftReport(
            total_elements=0,
            compared_finite=0,
            l1_error=0.0,
            l2_error=0.0,
            rmse=0.0,
            linf_error=0.0,
            relative_l2=0.0,
            cosine_similarity=1.0,
            mean_ulp_distance=0.0,
            max_ulp_distance=0,
            baseline_anomalies=b_anom,
            perturbed_anomalies=p_anom,
            new_non_finite_count=0,
            bit_exact=bit_exact,
        )

    b_f64 = b_arr.astype(np.float64, copy=False)
    p_f64 = p_arr.astype(np.float64, copy=False)
    b_finite = np.isfinite(b_f64)
    p_finite = np.isfinite(p_f64)
    mutually_finite = b_finite & p_finite
    new_non_finite_count = int(np.count_nonzero(b_finite & (~p_finite)))
    compared = int(np.count_nonzero(mutually_finite))

    if compared == 0:
        return NumericalDriftReport(
            total_elements=total,
            compared_finite=0,
            l1_error=math.nan,
            l2_error=math.nan,
            rmse=math.nan,
            linf_error=math.nan,
            relative_l2=math.nan,
            cosine_similarity=math.nan,
            mean_ulp_distance=math.nan,
            max_ulp_distance=0,
            baseline_anomalies=b_anom,
            perturbed_anomalies=p_anom,
            new_non_finite_count=new_non_finite_count,
            bit_exact=bit_exact,
        )

    b_vals = b_f64[mutually_finite]
    p_vals = p_f64[mutually_finite]
    diff = p_vals - b_vals
    abs_diff = np.abs(diff)

    l1_err = float(np.mean(abs_diff))
    l2_err = float(np.linalg.norm(diff))
    rmse = l2_err / math.sqrt(float(compared))
    linf_err = float(np.max(abs_diff))

    b_norm = float(np.linalg.norm(b_vals))
    p_norm = float(np.linalg.norm(p_vals))
    rel_l2 = l2_err / max(b_norm, eps)

    if b_norm == 0.0 and p_norm == 0.0:
        cosine = 1.0
    elif b_norm == 0.0 or p_norm == 0.0:
        cosine = 0.0
    else:
        raw_cos = float(np.dot(b_vals, p_vals)) / (b_norm * p_norm)
        cosine = max(-1.0, min(1.0, raw_cos))

    if b_arr.dtype == p_arr.dtype and b_arr.dtype in _IEEE_ULP_SPECS:
        ulp = compute_ulp_distance(b_arr, p_arr)
        ulp_valid = ulp[mutually_finite]
        mean_ulp = float(np.mean(ulp_valid.astype(np.float64)))
        max_ulp = int(np.max(ulp_valid))
    else:
        ulp_f64 = compute_ulp_distance(b_f64, p_f64)
        ulp_valid_f64 = ulp_f64[mutually_finite]
        mean_ulp = float(np.mean(ulp_valid_f64.astype(np.float64)))
        max_ulp = int(np.max(ulp_valid_f64))

    return NumericalDriftReport(
        total_elements=total,
        compared_finite=compared,
        l1_error=l1_err,
        l2_error=l2_err,
        rmse=rmse,
        linf_error=linf_err,
        relative_l2=rel_l2,
        cosine_similarity=cosine,
        mean_ulp_distance=mean_ulp,
        max_ulp_distance=max_ulp,
        baseline_anomalies=b_anom,
        perturbed_anomalies=p_anom,
        new_non_finite_count=new_non_finite_count,
        bit_exact=bit_exact,
    )


def stable_log_softmax(logits: ArrayLike, *, axis: int = -1) -> NDArray[np.float64]:
    """Compute numerically stable log-softmax along ``axis`` via log-sum-exp shift."""
    arr = _as_ndarray(logits, "logits").astype(np.float64, copy=False)
    if arr.ndim == 0 or arr.size == 0:
        raise KsharValidationError("stable_log_softmax requires a non-empty array with ndim >= 1")
    if not np.all(np.isfinite(arr)):
        raise KsharValidationError("stable_log_softmax received non-finite logits (NaN or Inf)")

    max_val = np.max(arr, axis=axis, keepdims=True)
    shifted = arr - max_val
    log_sum_exp = np.log(np.sum(np.exp(shifted), axis=axis, keepdims=True))
    out: NDArray[np.float64] = (shifted - log_sum_exp).astype(np.float64, copy=False)
    return out


def compute_softmax_kl_divergence(
    baseline_logits: ArrayLike,
    perturbed_logits: ArrayLike,
    *,
    axis: int = -1,
    eps: float = 1e-12,
) -> float:
    """Compute mean forward KL divergence D_KL(softmax(baseline) || softmax(perturbed)).

    Returns ``math.nan`` if ``perturbed_logits`` contains NaN/Inf values.
    """
    if eps <= 0.0:
        raise KsharValidationError("eps must be strictly positive")

    b_arr = _as_ndarray(baseline_logits, "baseline_logits").astype(np.float64, copy=False)
    p_arr = _as_ndarray(perturbed_logits, "perturbed_logits").astype(np.float64, copy=False)
    if b_arr.shape != p_arr.shape:
        raise KsharValidationError(
            f"Shape mismatch in compute_softmax_kl_divergence: {b_arr.shape} vs {p_arr.shape}"
        )
    if not np.all(np.isfinite(b_arr)):
        raise KsharValidationError("baseline_logits must contain only finite values")
    if not np.all(np.isfinite(p_arr)):
        return math.nan

    log_p = stable_log_softmax(b_arr, axis=axis)
    log_q = stable_log_softmax(p_arr, axis=axis)
    p_prob = np.exp(log_p)
    kl_per_slice = np.sum(p_prob * (log_p - log_q), axis=axis)
    mean_kl = float(np.mean(kl_per_slice))
    return max(0.0, mean_kl)


def compute_jensen_shannon_divergence(
    baseline_logits: ArrayLike,
    perturbed_logits: ArrayLike,
    *,
    axis: int = -1,
    eps: float = 1e-15,
) -> float:
    """Compute bounded symmetric Jensen-Shannon divergence in nats over softmax outputs."""
    if eps <= 0.0:
        raise KsharValidationError("eps must be strictly positive")

    b_arr = _as_ndarray(baseline_logits, "baseline_logits").astype(np.float64, copy=False)
    p_arr = _as_ndarray(perturbed_logits, "perturbed_logits").astype(np.float64, copy=False)
    if b_arr.shape != p_arr.shape:
        raise KsharValidationError(
            f"Shape mismatch in compute_jensen_shannon_divergence: {b_arr.shape} vs {p_arr.shape}"
        )
    if not np.all(np.isfinite(b_arr)):
        raise KsharValidationError("baseline_logits must contain only finite values")
    if not np.all(np.isfinite(p_arr)):
        return math.nan

    p_prob = np.exp(stable_log_softmax(b_arr, axis=axis))
    q_prob = np.exp(stable_log_softmax(p_arr, axis=axis))
    m_prob = np.clip(0.5 * (p_prob + q_prob), eps, 1.0)
    log_m = np.log(m_prob)
    log_p = np.log(np.clip(p_prob, eps, 1.0))
    log_q = np.log(np.clip(q_prob, eps, 1.0))

    kl_pm = np.sum(p_prob * (log_p - log_m), axis=axis)
    kl_qm = np.sum(q_prob * (log_q - log_m), axis=axis)
    mean_js = 0.5 * (float(np.mean(kl_pm)) + float(np.mean(kl_qm)))
    return max(0.0, mean_js)


def compute_topk_flip_rate(
    baseline_logits: ArrayLike,
    perturbed_logits: ArrayLike,
    *,
    k: int = 1,
    axis: int = -1,
) -> float:
    """Return fraction of examples along ``axis`` where top-k prediction set or argmax changed."""
    if k < 1:
        raise KsharValidationError("k must be >= 1")

    b_arr = _as_ndarray(baseline_logits, "baseline_logits")
    p_arr = _as_ndarray(perturbed_logits, "perturbed_logits")
    if b_arr.shape != p_arr.shape:
        raise KsharValidationError(
            f"Shape mismatch in compute_topk_flip_rate: {b_arr.shape} vs {p_arr.shape}"
        )
    if b_arr.ndim == 0 or b_arr.size == 0:
        raise KsharValidationError(
            "compute_topk_flip_rate requires non-empty logits with ndim >= 1"
        )

    norm_axis = axis if axis >= 0 else b_arr.ndim + axis
    if norm_axis < 0 or norm_axis >= b_arr.ndim:
        raise KsharValidationError(f"axis {axis} out of range for shape {b_arr.shape}")

    num_classes = b_arr.shape[norm_axis]
    if k > num_classes:
        raise KsharValidationError(f"k={k} exceeds class dimension size {num_classes}")

    if k == 1:
        b_top = np.argmax(b_arr, axis=norm_axis)
        p_top = np.argmax(p_arr, axis=norm_axis)
        # Non-finite perturbed rows automatically count as flipped predictions.
        p_has_nan = np.any(np.isnan(p_arr), axis=norm_axis)
        flipped = (b_top != p_top) | p_has_nan
        return float(np.mean(flipped.astype(np.float64)))

    b_moved = np.moveaxis(b_arr, norm_axis, -1).reshape(-1, num_classes)
    p_moved = np.moveaxis(p_arr, norm_axis, -1).reshape(-1, num_classes)
    total_rows = b_moved.shape[0]
    mismatches = 0
    for idx in range(total_rows):
        p_row = p_moved[idx]
        if not np.all(np.isfinite(p_row)):
            mismatches += 1
            continue
        b_indices = np.argsort(b_moved[idx], kind="stable")[-k:]
        p_indices = np.argsort(p_row, kind="stable")[-k:]
        if set(b_indices.tolist()) != set(p_indices.tolist()):
            mismatches += 1
    return float(mismatches) / float(total_rows)
