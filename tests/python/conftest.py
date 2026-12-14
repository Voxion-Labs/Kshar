# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Shared pytest fixtures for Kshar Python and native binding verification."""

from __future__ import annotations

from pathlib import Path
from types import ModuleType

import pytest

import kshar


@pytest.fixture(scope="session")
def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent.parent


@pytest.fixture(scope="session")
def core_module() -> ModuleType:
    return kshar.require_core()


@pytest.fixture()
def deterministic_seed() -> int:
    return 0x517CC1B727220A95
