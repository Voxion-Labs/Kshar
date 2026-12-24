# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Example 04: Per-layer numerical sensitivity sweep on a PyTorch neural network."""

from __future__ import annotations

import importlib.util

from kshar import core_available
from kshar.ml import SensitivityScanConfig, TorchModelAdapter, scan_model_sensitivity


def main() -> int:
    if importlib.util.find_spec("torch") is None:
        print("Optional dependency 'torch' is not installed; install with: pip install kshar[ml]")
        return 0
    if not core_available():
        print("kshar._core native extension is not built in this environment.")
        return 1

    import torch

    torch.manual_seed(2026)
    model = torch.nn.Sequential(
        torch.nn.Linear(16, 64),
        torch.nn.GELU(),
        torch.nn.Linear(64, 32),
        torch.nn.ReLU(),
        torch.nn.Linear(32, 10),
    )
    batch = torch.randn(32, 16, dtype=torch.float32)

    adapter = TorchModelAdapter(model, default_seed=0x517CC1B727220A95)
    config = SensitivityScanConfig(
        region="exponent",
        target_count=2,
        trials_per_target=8,
        base_seed=2026,
    )
    report = scan_model_sensitivity(adapter, batch, config=config)

    print(
        f"Scanned {len(report.layers)} layers ({report.total_trials} trials), "
        f"most sensitive: {report.most_sensitive_target}"
    )
    for layer in report.layers:
        print(
            f"  [rank {layer.rank}] {layer.target_name:<14} numel={layer.numel:<5} "
            f"mean_rel_l2={layer.mean_relative_l2:.4e} "
            f"nf_rate={layer.non_finite_trial_rate:.2%} score={layer.sensitivity_score:.4e}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
