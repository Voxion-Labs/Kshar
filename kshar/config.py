# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Immutable runtime and safety configuration for Kshar sessions."""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path

from kshar.exceptions import KsharConfigError

DEFAULT_SEED: int = 0x9E3779B97F4A7C15


@dataclass(frozen=True, slots=True)
class KsharConfig:
    """Validated runtime bounds and determinism configuration."""

    seed: int = DEFAULT_SEED
    wall_timeout_ms: int = 30_000
    max_rss_bytes: int = 4 * 1024 * 1024 * 1024
    max_temp_celsius: float = 95.0
    strict_determinism: bool = True
    trace_dir: Path = field(default_factory=lambda: Path("artifacts/traces"))
    plugin_dirs: tuple[Path, ...] = ()

    def __post_init__(self) -> None:
        if self.seed < 0 or self.seed >= (1 << 64):
            raise KsharConfigError("seed must fit in an unsigned 64-bit integer [0, 2^64)")
        if self.wall_timeout_ms < 0:
            raise KsharConfigError("wall_timeout_ms must be non-negative")
        if self.max_rss_bytes < 0:
            raise KsharConfigError("max_rss_bytes must be non-negative")
        if self.max_temp_celsius < 0.0 or self.max_temp_celsius > 150.0:
            raise KsharConfigError("max_temp_celsius must be within [0.0, 150.0]")

    @classmethod
    def from_env(cls) -> KsharConfig:
        """Construct configuration from optional ``KSHAR_*`` environment variables."""
        raw_seed = os.environ.get("KSHAR_SEED")
        seed = int(raw_seed, 0) if raw_seed is not None else DEFAULT_SEED

        raw_timeout = os.environ.get("KSHAR_WALL_TIMEOUT_MS")
        wall_timeout_ms = int(raw_timeout) if raw_timeout is not None else 30_000

        raw_rss = os.environ.get("KSHAR_MAX_RSS_MB")
        max_rss_bytes = (
            int(raw_rss) * 1024 * 1024 if raw_rss is not None else 4 * 1024 * 1024 * 1024
        )

        raw_temp = os.environ.get("KSHAR_MAX_TEMP_C")
        max_temp_celsius = float(raw_temp) if raw_temp is not None else 95.0

        raw_trace_dir = os.environ.get("KSHAR_TRACE_DIR")
        trace_dir = Path(raw_trace_dir) if raw_trace_dir else Path("artifacts/traces")

        return cls(
            seed=seed,
            wall_timeout_ms=wall_timeout_ms,
            max_rss_bytes=max_rss_bytes,
            max_temp_celsius=max_temp_celsius,
            trace_dir=trace_dir,
        )
