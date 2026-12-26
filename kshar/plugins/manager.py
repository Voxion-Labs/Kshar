# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Unified plugin registry and execution manager for native C++ and Python plugins."""

from __future__ import annotations

import importlib.util
import json
import sys
import time
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from numpy.typing import NDArray

from kshar import core_available, require_core
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharPluginError
from kshar.ml.base_adapter import BaseModelAdapter
from kshar.plugins.base import (
    FaultModelPlugin,
    KsharPythonPlugin,
    MetricProbePlugin,
    MlHookPlugin,
    PluginContext,
    PluginExecutionResult,
    StressKernelPlugin,
)
from kshar.plugins.manifest import (
    PluginManifest,
    discover_plugin_manifests,
    load_plugin_manifest,
    validate_runtime_parameters,
)


@dataclass(frozen=True, slots=True)
class RegisteredPluginInfo:
    """Descriptor for an active native or Python plugin registered in ``PluginManager``."""

    plugin_id: str
    name: str
    version: str
    author: str
    kind: str
    runtime: str
    manifest: PluginManifest | None = None
    source_path: Path | None = None


def _map_native_kind(core: Any, native_kind: Any) -> str:
    if native_kind == core.PluginKind.FAULT_MODEL:
        return "fault_model"
    if native_kind == core.PluginKind.STRESS_KERNEL:
        return "stress_kernel"
    return "metric_probe"


def _candidate_shared_lib_names(lib_stem: str) -> tuple[str, ...]:
    if sys.platform.startswith("win"):
        return (f"{lib_stem}.dll", f"lib{lib_stem}.dll")
    if sys.platform == "darwin":
        return (f"lib{lib_stem}.dylib", f"{lib_stem}.dylib")
    return (f"lib{lib_stem}.so", f"{lib_stem}.so")


def _find_native_library(manifest: PluginManifest) -> Path | None:
    if manifest.source_path is None or not manifest.library:
        return None
    base_dir = manifest.source_path.parent
    search_dirs = (
        base_dir,
        base_dir / "build",
        base_dir / "build" / "Release",
        base_dir / "build" / "Debug",
    )
    for directory in search_dirs:
        if not directory.is_dir():
            continue
        for fname in _candidate_shared_lib_names(manifest.library):
            candidate = directory / fname
            if candidate.is_file():
                return candidate
    return None


def _resolve_python_entrypoint(module: Any, entrypoint: str) -> KsharPythonPlugin:
    if ":" in entrypoint:
        attr_name = entrypoint.split(":", 1)[1].strip()
    else:
        attr_name = entrypoint.strip()

    target = getattr(module, attr_name, None)
    if target is None:
        raise KsharPluginError(f"Plugin entrypoint '{entrypoint}' not found in module")

    if callable(target) and not isinstance(target, KsharPythonPlugin):
        instance = target()
    else:
        instance = target
    if not isinstance(instance, KsharPythonPlugin):
        raise KsharPluginError(
            f"Entrypoint '{entrypoint}' did not yield a KsharPythonPlugin instance"
        )
    return instance


class PluginManager:
    """Lifecycle and execution coordinator spanning native C++20 and Python plugins."""

    def __init__(self) -> None:
        self._native_registry: Any = require_core().PluginRegistry() if core_available() else None
        self._python_plugins: dict[str, KsharPythonPlugin] = {}
        self._infos: dict[str, RegisteredPluginInfo] = {}

    def _require_info(
        self,
        plugin_id: str,
        expected_kind: str | None = None,
    ) -> RegisteredPluginInfo:
        info = self._infos.get(plugin_id)
        if info is None:
            known = ", ".join(sorted(self._infos.keys())) or "<none>"
            raise KsharPluginError(f"Plugin '{plugin_id}' is not loaded (loaded: {known})")
        if expected_kind is not None and info.kind != expected_kind:
            raise KsharPluginError(
                f"Plugin '{plugin_id}' has kind '{info.kind}', expected '{expected_kind}'"
            )
        return info

    def load_native(
        self,
        library_path: str | Path,
        *,
        manifest_path: str | Path | None = None,
    ) -> RegisteredPluginInfo:
        """Load and validate a native C11/C++20 shared-library plugin."""
        if self._native_registry is None:
            raise KsharPluginError("Native plugin loading requires compiled kshar._core")

        lib_path = Path(library_path)
        manifest = load_plugin_manifest(manifest_path) if manifest_path is not None else None
        plugin_id = str(self._native_registry.load_native(str(lib_path)))

        if plugin_id in self._python_plugins:
            self._native_registry.unload(plugin_id)
            raise KsharPluginError(f"Plugin id '{plugin_id}' collides with loaded Python plugin")

        core = require_core()
        loaded_meta = next(
            (item for item in self._native_registry.list_plugins() if item.plugin_id == plugin_id),
            None,
        )
        if loaded_meta is None:
            raise KsharPluginError(f"Native plugin '{plugin_id}' missing from registry listing")

        kind = _map_native_kind(core, loaded_meta.kind)
        if manifest is not None:
            if manifest.plugin_id != plugin_id:
                self._native_registry.unload(plugin_id)
                raise KsharPluginError(
                    f"Manifest id '{manifest.plugin_id}' != binary id '{plugin_id}'"
                )
            if manifest.kind != kind:
                self._native_registry.unload(plugin_id)
                raise KsharPluginError(f"Manifest kind '{manifest.kind}' != binary kind '{kind}'")

        info = RegisteredPluginInfo(
            plugin_id=plugin_id,
            name=str(loaded_meta.name),
            version=str(loaded_meta.version),
            author=str(loaded_meta.author),
            kind=kind,
            runtime=manifest.runtime if manifest is not None else "cpp20",
            manifest=manifest,
            source_path=lib_path,
        )
        self._infos[plugin_id] = info
        return info

    def register_python(
        self,
        plugin: KsharPythonPlugin,
        *,
        manifest: PluginManifest | None = None,
        source_path: Path | None = None,
    ) -> RegisteredPluginInfo:
        """Validate, initialize, and register an in-memory ``KsharPythonPlugin`` instance."""
        if not isinstance(plugin, KsharPythonPlugin):
            raise KsharPluginError("Plugin must inherit from KsharPythonPlugin")

        meta = plugin.metadata
        if meta.plugin_id in self._infos:
            raise KsharPluginError(f"Plugin '{meta.plugin_id}' is already registered")

        if manifest is not None:
            if manifest.plugin_id != meta.plugin_id:
                raise KsharPluginError(
                    f"Manifest id '{manifest.plugin_id}' != plugin id '{meta.plugin_id}'"
                )
            if manifest.kind != meta.kind:
                raise KsharPluginError(
                    f"Manifest kind '{manifest.kind}' != plugin kind '{meta.kind}'"
                )
            if manifest.version != meta.version:
                raise KsharPluginError(
                    f"Manifest version '{manifest.version}' != plugin version '{meta.version}'"
                )
            plugin.validate_config(manifest.defaults)

        plugin.initialize()
        info = RegisteredPluginInfo(
            plugin_id=meta.plugin_id,
            name=meta.name,
            version=meta.version,
            author=meta.author,
            kind=meta.kind,
            runtime="python",
            manifest=manifest,
            source_path=source_path,
        )
        self._python_plugins[meta.plugin_id] = plugin
        self._infos[meta.plugin_id] = info
        return info

    def load_python(
        self,
        path: str | Path,
        *,
        entrypoint: str = "create_plugin",
    ) -> RegisteredPluginInfo:
        """Load a Python plugin from a ``plugin.toml`` manifest, directory, or ``.py`` file."""
        target = Path(path)
        manifest: PluginManifest | None = None

        if target.is_dir():
            target = target / "plugin.toml"

        if target.name.endswith(".toml"):
            manifest = load_plugin_manifest(target)
            if manifest.runtime != "python":
                raise KsharPluginError(
                    f"Manifest '{target}' has runtime='{manifest.runtime}', expected 'python'"
                )
            module_rel = manifest.module or f"{manifest.plugin_id.replace('.', '_')}.py"
            py_path = (target.parent / module_rel).resolve()
            effective_entry = manifest.entrypoint
        elif target.suffix.lower() == ".py":
            py_path = target.resolve()
            sibling_toml = py_path.with_name("plugin.toml")
            if sibling_toml.is_file():
                manifest = load_plugin_manifest(sibling_toml)
            effective_entry = manifest.entrypoint if manifest is not None else entrypoint
        else:
            raise KsharPluginError(f"Unsupported Python plugin path '{target}'")

        if not py_path.is_file():
            raise KsharPluginError(f"Python plugin source file not found: {py_path}")

        mod_name = f"_kshar_dyn_plugin_{abs(hash(str(py_path)))}"
        spec = importlib.util.spec_from_file_location(mod_name, py_path)
        if spec is None or spec.loader is None:
            raise KsharPluginError(f"Unable to load import spec for '{py_path}'")
        module = importlib.util.module_from_spec(spec)
        sys.modules[mod_name] = module
        spec.loader.exec_module(module)

        instance = _resolve_python_entrypoint(module, effective_entry)
        return self.register_python(instance, manifest=manifest, source_path=py_path)

    def discover_and_load(
        self,
        search_dirs: Sequence[Path],
        *,
        include_native: bool = True,
        include_python: bool = True,
    ) -> tuple[RegisteredPluginInfo, ...]:
        """Discover ``plugin.toml`` manifests and load all available plugins."""
        loaded: list[RegisteredPluginInfo] = []
        manifests = discover_plugin_manifests(search_dirs)
        for manifest in manifests:
            if manifest.plugin_id in self._infos:
                continue
            if manifest.runtime == "python" and include_python and manifest.source_path is not None:
                loaded.append(self.load_python(manifest.source_path))
            elif manifest.runtime in ("cpp20", "c11") and include_native:
                lib_path = _find_native_library(manifest)
                if lib_path is not None and self._native_registry is not None:
                    loaded.append(self.load_native(lib_path, manifest_path=manifest.source_path))
        return tuple(loaded)

    def unload(self, plugin_id: str) -> None:
        """Unload and invoke lifecycle teardown for a registered plugin."""
        info = self._require_info(plugin_id)
        if info.runtime == "python":
            plugin = self._python_plugins.pop(plugin_id)
            plugin.shutdown()
        elif self._native_registry is not None:
            self._native_registry.unload(plugin_id)
        del self._infos[plugin_id]

    def clear(self) -> None:
        """Unload every registered Python and native plugin."""
        for pid in tuple(self._python_plugins.keys()):
            plugin = self._python_plugins.pop(pid)
            plugin.shutdown()
        if self._native_registry is not None:
            self._native_registry.clear()
        self._infos.clear()

    def list_plugins(self) -> tuple[RegisteredPluginInfo, ...]:
        """Return registered plugins sorted deterministically by ``plugin_id``."""
        return tuple(self._infos[k] for k in sorted(self._infos.keys()))

    def get_info(self, plugin_id: str) -> RegisteredPluginInfo:
        """Return registration metadata for ``plugin_id``."""
        return self._require_info(plugin_id)

    def _prepare_context(
        self,
        info: RegisteredPluginInfo,
        seed: int,
        intensity: float,
        params: Mapping[str, Any] | None,
    ) -> PluginContext:
        if info.manifest is not None:
            validated = validate_runtime_parameters(info.manifest, params, intensity=intensity)
        else:
            validated = dict(params) if params is not None else {}
        return PluginContext(seed=seed, intensity=intensity, params=validated)

    def execute_fault(
        self,
        plugin_id: str,
        tensor: NDArray[Any],
        *,
        seed: int = DEFAULT_SEED,
        intensity: float = 1.0,
        params: Mapping[str, Any] | None = None,
    ) -> PluginExecutionResult:
        """Execute a registered ``fault_model`` plugin onto a host NumPy array."""
        info = self._require_info(plugin_id, expected_kind="fault_model")
        ctx = self._prepare_context(info, seed, intensity, params)

        if info.runtime == "python":
            plugin = self._python_plugins[plugin_id]
            if not isinstance(plugin, FaultModelPlugin):
                raise KsharPluginError(f"Plugin '{plugin_id}' is not a FaultModelPlugin")
            plugin.validate_config(ctx.params)
            t0 = time.perf_counter_ns()
            res = plugin.apply_fault(tensor, ctx)
            elapsed = max(res.elapsed_ns, time.perf_counter_ns() - t0)
            return PluginExecutionResult(
                plugin_id=plugin_id,
                kind="fault_model",
                runtime="python",
                ops_completed=res.ops_completed,
                bytes_touched=res.bytes_touched,
                elapsed_ns=elapsed,
                digest=res.digest,
                metric_value=res.metric_value,
                details=res.details,
            )

        core = require_core()
        params_json = json.dumps(ctx.params, sort_keys=True) if ctx.params else ""
        status, stats = self._native_registry.execute_fault(
            plugin_id, tensor, ctx.seed, ctx.intensity, params_json
        )
        if status != core.StatusCode.OK:
            msg = str(core.status_message(status))
            raise KsharPluginError(f"Native plugin '{plugin_id}' fault failed: {msg}")
        return PluginExecutionResult(
            plugin_id=plugin_id,
            kind="fault_model",
            runtime=info.runtime,
            ops_completed=int(stats.ops_completed),
            bytes_touched=int(stats.bytes_touched),
            elapsed_ns=int(stats.elapsed_ns),
            digest=int(stats.digest),
            metric_value=float(stats.metric_value),
        )

    def execute_stress(
        self,
        plugin_id: str,
        *,
        threads: int = 1,
        duration_ms: int = 50,
        max_iterations: int = 2048,
        seed: int = DEFAULT_SEED,
        params: Mapping[str, Any] | None = None,
    ) -> PluginExecutionResult:
        """Execute a registered ``stress_kernel`` plugin."""
        info = self._require_info(plugin_id, expected_kind="stress_kernel")
        ctx = self._prepare_context(info, seed, 1.0, params)

        if info.runtime == "python":
            plugin = self._python_plugins[plugin_id]
            if not isinstance(plugin, StressKernelPlugin):
                raise KsharPluginError(f"Plugin '{plugin_id}' is not a StressKernelPlugin")
            plugin.validate_config(ctx.params)
            return plugin.run_stress(
                threads=threads,
                duration_ms=duration_ms,
                max_iterations=max_iterations,
                ctx=ctx,
            )

        core = require_core()
        params_json = json.dumps(ctx.params, sort_keys=True) if ctx.params else ""
        status, stats = self._native_registry.execute_stress(
            plugin_id, threads, duration_ms, max_iterations, ctx.seed, params_json
        )
        if status != core.StatusCode.OK:
            msg = str(core.status_message(status))
            raise KsharPluginError(f"Native plugin '{plugin_id}' stress failed: {msg}")
        return PluginExecutionResult(
            plugin_id=plugin_id,
            kind="stress_kernel",
            runtime=info.runtime,
            ops_completed=int(stats.ops_completed),
            bytes_touched=int(stats.bytes_touched),
            elapsed_ns=int(stats.elapsed_ns),
            digest=int(stats.digest),
            metric_value=float(stats.metric_value),
        )

    def execute_metric(
        self,
        plugin_id: str,
        baseline: NDArray[Any],
        perturbed: NDArray[Any],
        *,
        seed: int = DEFAULT_SEED,
        params: Mapping[str, Any] | None = None,
    ) -> PluginExecutionResult:
        """Execute a registered Python ``metric_probe`` plugin."""
        info = self._require_info(plugin_id, expected_kind="metric_probe")
        ctx = self._prepare_context(info, seed, 1.0, params)
        plugin = self._python_plugins.get(plugin_id)
        if not isinstance(plugin, MetricProbePlugin):
            raise KsharPluginError(f"Plugin '{plugin_id}' is not a MetricProbePlugin")
        plugin.validate_config(ctx.params)
        return plugin.evaluate_metric(baseline, perturbed, ctx)

    def execute_ml_hook(
        self,
        plugin_id: str,
        adapter: BaseModelAdapter,
        inputs: Any,
        *,
        seed: int = DEFAULT_SEED,
        intensity: float = 1.0,
        params: Mapping[str, Any] | None = None,
    ) -> PluginExecutionResult:
        """Execute a registered Python ``ml_hook`` plugin on ``adapter``."""
        info = self._require_info(plugin_id, expected_kind="ml_hook")
        ctx = self._prepare_context(info, seed, intensity, params)
        plugin = self._python_plugins.get(plugin_id)
        if not isinstance(plugin, MlHookPlugin):
            raise KsharPluginError(f"Plugin '{plugin_id}' is not an MlHookPlugin")
        plugin.validate_config(ctx.params)
        return plugin.evaluate_model(adapter, inputs, ctx)

    def __enter__(self) -> PluginManager:
        return self

    def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        self.clear()
