# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Kshar: ML numerical resilience, silent data corruption, and hardware-stress lab."""

from __future__ import annotations

from types import ModuleType

from kshar.config import KsharConfig
from kshar.exceptions import (
    KsharBufferError,
    KsharBuildError,
    KsharConfigError,
    KsharError,
    KsharPluginError,
    KsharTraceError,
    KsharValidationError,
    KsharWatchdogError,
)

_CORE_MODULE: ModuleType | None
_CORE_IMPORT_ERROR: ImportError | None

try:
    from kshar import _core as _CORE_MODULE

    _CORE_IMPORT_ERROR = None
except ImportError as exc:
    _CORE_MODULE = None
    _CORE_IMPORT_ERROR = exc

__version__: str = (
    str(getattr(_CORE_MODULE, "__version__", "0.1.0")) if _CORE_MODULE is not None else "0.1.0"
)
ABI_VERSION: int = int(getattr(_CORE_MODULE, "abi_version", 1)) if _CORE_MODULE is not None else 1
CACHE_LINE_BYTES: int = (
    int(getattr(_CORE_MODULE, "cache_line_bytes", 64)) if _CORE_MODULE is not None else 64
)


def core_available() -> bool:
    """Return True when the compiled C++20 nanobind extension module is loaded."""
    return _CORE_MODULE is not None


def require_core() -> ModuleType:
    """Return the compiled C++20 nanobind module or raise KsharBuildError."""
    if _CORE_MODULE is None:
        raise KsharBuildError(
            "Compiled C++20 extension module 'kshar._core' is unavailable. "
            f"Build/install Kshar with CMake + nanobind first ({_CORE_IMPORT_ERROR})."
        )
    return _CORE_MODULE


def core_build_version() -> str:
    """Return the version string compiled into the C++20 core library."""
    core = require_core()
    return str(core.core_build_version())


__all__ = [
    "ABI_VERSION",
    "CACHE_LINE_BYTES",
    "KsharBufferError",
    "KsharBuildError",
    "KsharConfig",
    "KsharConfigError",
    "KsharError",
    "KsharPluginError",
    "KsharTraceError",
    "KsharValidationError",
    "KsharWatchdogError",
    "__version__",
    "core_available",
    "core_build_version",
    "require_core",
]
