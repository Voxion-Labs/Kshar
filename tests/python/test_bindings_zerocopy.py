# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Verification tests for the compiled nanobind C++20 bridge and core metadata."""

from __future__ import annotations

import subprocess
import sys
from types import ModuleType

import pytest

import kshar
from kshar.config import KsharConfig
from kshar.exceptions import KsharConfigError


def test_core_module_metadata(core_module: ModuleType) -> None:
    assert kshar.core_available() is True
    assert kshar.__version__ == "0.1.0"
    assert core_module.__version__ == "0.1.0"
    assert kshar.core_build_version() == "0.1.0"
    assert int(core_module.abi_version) == 1
    assert int(core_module.cache_line_bytes) == 64


def test_core_enums_and_status_messages(core_module: ModuleType) -> None:
    assert core_module.status_message(core_module.StatusCode.OK) == "ok"
    assert (
        core_module.status_message(core_module.StatusCode.READ_ONLY_BUFFER)
        == "target buffer is read-only"
    )
    assert core_module.DType.FLOAT32 != core_module.DType.FLOAT64


def test_config_validation() -> None:
    cfg = KsharConfig()
    assert cfg.wall_timeout_ms == 30_000
    with pytest.raises(KsharConfigError):
        KsharConfig(seed=-1)
    with pytest.raises(KsharConfigError):
        KsharConfig(max_temp_celsius=200.0)


def test_python_module_entrypoint() -> None:
    out = subprocess.check_output(
        [sys.executable, "-m", "kshar", "--version"],
        text=True,
    ).strip()
    assert out == "kshar 0.1.0"
