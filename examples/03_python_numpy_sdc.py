# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Example 03: Silent data corruption (SDC) and sensitivity scan on a NumPy MLP."""

from __future__ import annotations

from collections.abc import Mapping
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import core_available
from kshar.ml import (
    NumpyModelAdapter,
    compute_jensen_shannon_divergence,
    compute_softmax_kl_divergence,
    compute_topk_flip_rate,
    scan_bit_region_sensitivity,
)


def mlp_forward(params: Mapping[str, NDArray[Any]], x: NDArray[Any]) -> NDArray[Any]:
    """Deterministic two-layer feed-forward classifier."""
    h = np.maximum(0.0, x @ params["fc1.weight"] + params["fc1.bias"])
    logits: NDArray[Any] = h @ params["fc2.weight"] + params["fc2.bias"]
    return logits


def main() -> int:
    if not core_available():
        print("kshar._core native extension is not built in this environment.")
        return 1

    rng = np.random.default_rng(2026)
    params: dict[str, NDArray[Any]] = {
        "fc1.weight": rng.normal(0.0, 0.75, size=(16, 32)).astype(np.float32),
        "fc1.bias": np.zeros(32, dtype=np.float32),
        "fc2.weight": rng.normal(0.0, 0.35, size=(32, 8)).astype(np.float32),
        "fc2.bias": np.zeros(8, dtype=np.float32),
    }
    x_eval = rng.normal(0.0, 1.0, size=(64, 16)).astype(np.float32)

    adapter = NumpyModelAdapter(params, mlp_forward, default_seed=42)
    baseline = adapter.forward(x_eval)

    outcome, drift = adapter.evaluate_fault(
        x_eval,
        "fc1.weight",
        region="exponent",
        target_count=4,
        seed=1001,
        baseline_output=baseline,
    )
    print(
        f"Injected {outcome.bits_flipped} exponent bits in fc1.weight -> "
        f"rel_L2={drift.relative_l2:.4e}, new_nan_inf={drift.new_non_finite_count}"
    )

    with adapter as ctx:
        ctx.inject_bitflips("fc2.weight", region="exponent", target_count=3, seed=2002)
        perturbed = ctx.forward(x_eval)
        kl = compute_softmax_kl_divergence(baseline, perturbed)
        js = compute_jensen_shannon_divergence(baseline, perturbed)
        flip_rate = compute_topk_flip_rate(baseline, perturbed, k=1)
        print(f"fc2.weight SDC metrics: KL={kl:.4e}, JS={js:.4e}, top1_flip={flip_rate:.2%}")

    # Verify automatic clean restore on context exit.
    np.testing.assert_array_equal(adapter.forward(x_eval), baseline)

    region_profile = scan_bit_region_sensitivity(
        adapter,
        x_eval,
        "fc1.weight",
        regions=("mantissa", "exponent", "sign"),
        trials_per_region=12,
        target_count=2,
        base_seed=42,
    )
    print("Bit-region fragility summary (fc1.weight):")
    for region_name, summary in region_profile.items():
        print(
            f"  region={region_name:<8} score={summary.sensitivity_score:.4e} "
            f"nf_rate={summary.non_finite_trial_rate:.2%}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
