# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Exception hierarchy for Kshar Python orchestration and native bridge errors."""

from __future__ import annotations


class KsharError(Exception):
    """Base exception for all Kshar runtime, configuration, and verification errors."""


class KsharBuildError(KsharError):
    """Raised when the compiled C++20 extension or native library is unavailable."""


class KsharConfigError(KsharError):
    """Raised when configuration bounds or environment overrides are invalid."""


class KsharValidationError(KsharError):
    """Raised when campaign, plugin manifest, or schema validation fails."""


class KsharBufferError(KsharError):
    """Raised when a target tensor buffer is read-only, strided invalidly, or misaligned."""


class KsharWatchdogError(KsharError):
    """Raised when a run is aborted by wall-clock, RSS memory, or thermal watchdogs."""


class KsharPluginError(KsharError):
    """Raised when a native C++ or Python plugin fails ABI or contract verification."""


class KsharTraceError(KsharError):
    """Raised when reading or writing a ``.ksharbin`` binary trace fails integrity checks."""
