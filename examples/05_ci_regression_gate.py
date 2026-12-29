# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Example 05: CI numerical drift and performance regression gate using Kshar SDK."""

from __future__ import annotations

import argparse
import copy
from typing import Any

import numpy as np
from numpy.typing import NDArray

from kshar import core_available
from kshar.analytics import RegressionThresholds, format_diff_markdown
from kshar.api import connect


def _forward(params: dict[str, NDArray[Any]] | Any, x: NDArray[Any]) -> NDArray[Any]:
    h = np.maximum(0.0, x @ params["w1"] + params["b1"])
    out: NDArray[Any] = h @ params["w2"]
    return out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run a Kshar CI numerical regression gate.")
    parser.add_argument(
        "--simulate-regression",
        action="store_true",
        help="Inject an artificial non-finite & latency regression to demonstrate gate failure.",
    )
    args = parser.parse_args(argv)

    if not core_available():
        print("kshar._core native extension is unavailable in this environment.")
        return 1

    rng = np.random.default_rng(2026)
    x = rng.normal(0.0, 1.0, size=(12, 8)).astype(np.float32)

    with connect() as client:
        adapter = client.numpy_adapter(
            {
                "w1": rng.normal(0.0, 0.5, size=(8, 16)).astype(np.float32),
                "b1": np.full(16, 1.5, dtype=np.float32),
                "w2": rng.normal(0.0, 0.25, size=(16, 4)).astype(np.float32),
            },
            _forward,
        )
        baseline = client.run_profile(
            "ml_layer_sensitivity",
            model_adapter=adapter,
            model_inputs=x,
            seed_override=1001,
        )
        base_doc = baseline.to_report_dict()

        if bool(args.simulate_regression):
            cand_doc = copy.deepcopy(base_doc)
            cand_doc["run_id"] = "candidate-simulated-regression"
            if cand_doc.get("ml_sensitivity", {}).get("layers"):
                cand_doc["ml_sensitivity"]["layers"][0]["non_finite_trial_rate"] = 0.5
        else:
            cand = client.run_profile(
                "ml_layer_sensitivity",
                model_adapter=adapter,
                model_inputs=x,
                seed_override=1001,
            )
            cand_doc = cand.to_report_dict()

        diff = client.diff(
            base_doc,
            cand_doc,
            thresholds=RegressionThresholds(
                max_latency_p99_regression_ratio=0.50,
                max_non_finite_rate_delta=0.0,
            ),
        )
        print(format_diff_markdown(diff), end="")
        return 0 if diff.passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
