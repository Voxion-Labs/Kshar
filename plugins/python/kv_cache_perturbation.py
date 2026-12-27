# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Sample Python fault-model plugin perturbing transformer KV-cache tensor windows."""

from __future__ import annotations

import time
from collections.abc import Mapping
from typing import Any

from numpy.typing import NDArray

from kshar.exceptions import KsharPluginError
from kshar.ml import inject_host_buffer
from kshar.plugins import (
    FaultModelPlugin,
    PluginContext,
    PluginExecutionResult,
    PluginMetadata,
    compute_array_digest_u64,
)


class KvCachePerturbationPlugin(FaultModelPlugin):
    """Injects deterministic zero-copy faults into recent token windows of KV-cache tensors."""

    _META = PluginMetadata(
        plugin_id="voxion.kv_cache_perturbation",
        name="Transformer KV-Cache Perturbation",
        version="1.0.0",
        author="Voxion Labs",
        kind="fault_model",
        description="Targets strided KV-cache tail tokens/heads with bounded IEEE-754 bit-flips.",
        capabilities=("zero_copy", "strided_kv_window", "deterministic_seed"),
    )

    @property
    def metadata(self) -> PluginMetadata:
        return self._META

    def validate_config(self, params: Mapping[str, Any]) -> None:
        base_rate = float(params.get("base_rate", 0.02))
        tail_tokens = int(params.get("tail_tokens", 0))
        target_count = int(params.get("target_count", 0))
        bits_per_element = int(params.get("bits_per_element", 1))
        if base_rate < 0.0 or base_rate > 1.0:
            raise KsharPluginError("base_rate must be within [0.0, 1.0]")
        if tail_tokens < 0:
            raise KsharPluginError("tail_tokens must be >= 0")
        if target_count < 0:
            raise KsharPluginError("target_count must be >= 0")
        if bits_per_element < 1 or bits_per_element > 64:
            raise KsharPluginError("bits_per_element must be in [1, 64]")

    def apply_fault(self, tensor: NDArray[Any], ctx: PluginContext) -> PluginExecutionResult:
        t0 = time.perf_counter_ns()
        self.validate_config(ctx.params)

        region = str(ctx.params.get("region", "mantissa"))
        tail_tokens = int(ctx.params.get("tail_tokens", 0))
        target_count = int(ctx.params.get("target_count", 0))
        bits_per_element = int(ctx.params.get("bits_per_element", 1))
        base_rate = float(ctx.params.get("base_rate", 0.02))
        head_index = ctx.params.get("head_index")

        view = tensor
        if head_index is not None:
            if view.ndim < 3:
                raise KsharPluginError("head_index requires a tensor with ndim >= 3")
            h_idx = int(head_index)
            view = view[:, h_idx : h_idx + 1, ...]
        if tail_tokens > 0:
            if view.ndim < 2:
                raise KsharPluginError("tail_tokens requires a tensor with ndim >= 2")
            seq_slice = min(tail_tokens, int(view.shape[-2]))
            view = view[..., -seq_slice:, :]

        if ctx.dry_run:
            elapsed = max(1, time.perf_counter_ns() - t0)
            return PluginExecutionResult(
                plugin_id=self._META.plugin_id,
                kind=self._META.kind,
                runtime="python",
                ops_completed=0,
                bytes_touched=0,
                elapsed_ns=elapsed,
                digest=compute_array_digest_u64(tensor),
                details={"dry_run": True, "window_shape": list(view.shape)},
            )

        effective_rate = 0.0 if target_count > 0 else min(1.0, max(0.0, base_rate * ctx.intensity))
        outcome = inject_host_buffer(
            view,
            target_name="kv_cache_window",
            region=region,
            bits_per_element=bits_per_element,
            injection_rate=effective_rate,
            target_count=target_count,
            seed=ctx.seed,
        )
        elapsed = max(outcome.elapsed_ns, time.perf_counter_ns() - t0)
        return PluginExecutionResult(
            plugin_id=self._META.plugin_id,
            kind=self._META.kind,
            runtime="python",
            ops_completed=outcome.elements_mutated,
            bytes_touched=int(view.nbytes),
            elapsed_ns=elapsed,
            digest=compute_array_digest_u64(tensor),
            metric_value=float(outcome.bits_flipped),
            details={
                "window_shape": list(view.shape),
                "bits_flipped": outcome.bits_flipped,
                "nan_inf_induced": outcome.nan_inf_induced,
                "subnormals_induced": outcome.subnormals_induced,
            },
        )


def create_plugin() -> FaultModelPlugin:
    """Plugin factory entrypoint loaded by ``kshar.plugins.PluginManager``."""
    return KvCachePerturbationPlugin()
