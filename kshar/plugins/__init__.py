# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Python Plugin SDK contracts, manifest parsing, lifecycle manager, and scaffolding."""

from __future__ import annotations

from kshar.plugins.base import (
    FaultModelPlugin,
    KsharPythonPlugin,
    MetricProbePlugin,
    MlHookPlugin,
    PluginContext,
    PluginExecutionResult,
    PluginMetadata,
    StressKernelPlugin,
    compute_array_digest_u64,
)
from kshar.plugins.manager import PluginManager, RegisteredPluginInfo
from kshar.plugins.manifest import (
    VALID_PLUGIN_KINDS,
    VALID_PLUGIN_RUNTIMES,
    ParameterSpec,
    PluginManifest,
    PluginSafetySpec,
    discover_plugin_manifests,
    load_plugin_manifest,
    parse_plugin_manifest,
    validate_plugin_id,
    validate_plugin_semver,
    validate_runtime_parameters,
)
from kshar.plugins.scaffold import scaffold_cpp_plugin, scaffold_python_plugin

__all__ = [
    "VALID_PLUGIN_KINDS",
    "VALID_PLUGIN_RUNTIMES",
    "FaultModelPlugin",
    "KsharPythonPlugin",
    "MetricProbePlugin",
    "MlHookPlugin",
    "ParameterSpec",
    "PluginContext",
    "PluginExecutionResult",
    "PluginManager",
    "PluginManifest",
    "PluginMetadata",
    "PluginSafetySpec",
    "RegisteredPluginInfo",
    "StressKernelPlugin",
    "compute_array_digest_u64",
    "discover_plugin_manifests",
    "load_plugin_manifest",
    "parse_plugin_manifest",
    "scaffold_cpp_plugin",
    "scaffold_python_plugin",
    "validate_plugin_id",
    "validate_plugin_semver",
    "validate_runtime_parameters",
]
