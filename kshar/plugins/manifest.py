# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Plugin manifest TOML/JSON loader, schema validator, and parameter checker."""

from __future__ import annotations

import json
import re
import tomllib
from collections.abc import Mapping, Sequence
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from kshar import core_available, require_core
from kshar.campaigns.loader import compute_config_digest, load_schema, validate_against_schema
from kshar.exceptions import KsharPluginError, KsharValidationError

_PLUGIN_ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{1,63}$")
_SEMVER_RE = re.compile(
    r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?$"
)
VALID_PLUGIN_KINDS = frozenset({"fault_model", "stress_kernel", "metric_probe", "ml_hook"})
VALID_PLUGIN_RUNTIMES = frozenset({"cpp20", "c11", "python"})


@dataclass(frozen=True, slots=True)
class ParameterSpec:
    """Typed runtime parameter declaration extracted from ``[parameters.<name>]``."""

    name: str
    param_type: str
    default: Any = None
    minimum: float | None = None
    maximum: float | None = None
    description: str = ""


@dataclass(frozen=True, slots=True)
class PluginSafetySpec:
    """Safety and isolation flags declared by a plugin manifest."""

    deterministic: bool = True
    thread_safe: bool = True
    allows_device_memory: bool = False
    max_intensity: float | None = None


@dataclass(frozen=True, slots=True)
class PluginManifest:
    """Validated immutable descriptor for a native C++/C or Python Kshar plugin."""

    schema_version: int
    plugin_id: str
    name: str
    version: str
    author: str
    kind: str
    runtime: str
    entrypoint: str
    library: str | None = None
    module: str | None = None
    description: str = ""
    abi_version: int = 1
    license: str = ""
    capabilities: tuple[str, ...] = ()
    defaults: dict[str, Any] = field(default_factory=dict)
    parameters: dict[str, ParameterSpec] = field(default_factory=dict)
    safety: PluginSafetySpec = field(default_factory=PluginSafetySpec)
    manifest_digest_sha256: str = ""
    source_path: Path | None = None


def validate_plugin_id(plugin_id: str) -> None:
    """Verify canonical dotted identifier grammar for a plugin."""
    if not _PLUGIN_ID_RE.match(plugin_id):
        raise KsharPluginError(f"Invalid plugin id '{plugin_id}'")
    if core_available() and not bool(require_core().is_valid_plugin_id(plugin_id)):
        raise KsharPluginError(f"Native core rejected plugin id '{plugin_id}'")


def validate_plugin_semver(version: str) -> None:
    """Verify strict ``MAJOR.MINOR.PATCH`` semantic version grammar."""
    if not _SEMVER_RE.match(version):
        raise KsharPluginError(f"Invalid plugin semantic version '{version}'")
    core_semver = version.split("-", 1)[0].split("+", 1)[0]
    if core_available() and not bool(require_core().is_valid_semver(core_semver)):
        raise KsharPluginError(f"Native core rejected plugin semver '{version}'")


def parse_plugin_manifest(
    raw_payload: Mapping[str, Any],
    *,
    schemas_dir: Path | None = None,
    source_path: Path | None = None,
) -> PluginManifest:
    """Validate and construct a ``PluginManifest`` from an in-memory mapping."""
    payload = dict(raw_payload)
    schema = load_schema("plugin_manifest_v1.schema.json", schemas_dir=schemas_dir)
    try:
        validate_against_schema(payload, schema)
    except KsharValidationError as exc:
        raise KsharPluginError(str(exc)) from exc

    if payload.get("schema_version") != 1:
        raise KsharPluginError(
            f"Unsupported plugin manifest schema_version: {payload.get('schema_version')!r}"
        )

    plugin_obj = payload.get("plugin")
    if not isinstance(plugin_obj, Mapping):
        raise KsharPluginError("Plugin manifest must contain a [plugin] table")

    plugin_id = str(plugin_obj.get("id", "")).strip()
    validate_plugin_id(plugin_id)
    version = str(plugin_obj.get("version", "")).strip()
    validate_plugin_semver(version)

    name = str(plugin_obj.get("name", "")).strip()
    author = str(plugin_obj.get("author", "")).strip()
    kind = str(plugin_obj.get("kind", "")).strip()
    runtime = str(plugin_obj.get("runtime", "")).strip()
    entrypoint = str(plugin_obj.get("entrypoint", "")).strip()
    if not name or not author or not entrypoint:
        raise KsharPluginError("plugin.name, plugin.author, and plugin.entrypoint are required")
    if kind not in VALID_PLUGIN_KINDS:
        raise KsharPluginError(f"Unsupported plugin.kind '{kind}'")
    if runtime not in VALID_PLUGIN_RUNTIMES:
        raise KsharPluginError(f"Unsupported plugin.runtime '{runtime}'")

    raw_caps = plugin_obj.get("capabilities", [])
    capabilities = tuple(str(c) for c in raw_caps) if isinstance(raw_caps, list) else ()

    raw_defaults = payload.get("defaults", {})
    defaults = dict(raw_defaults) if isinstance(raw_defaults, Mapping) else {}

    raw_params = payload.get("parameters", {})
    params_map: dict[str, ParameterSpec] = {}
    if isinstance(raw_params, Mapping):
        for p_name, p_spec_raw in raw_params.items():
            if not isinstance(p_spec_raw, Mapping):
                raise KsharPluginError(f"Parameter declaration '{p_name}' must be a table")
            p_type = str(p_spec_raw.get("type", ""))
            min_raw = p_spec_raw.get("minimum")
            max_raw = p_spec_raw.get("maximum")
            params_map[str(p_name)] = ParameterSpec(
                name=str(p_name),
                param_type=p_type,
                default=p_spec_raw.get("default"),
                minimum=float(min_raw) if min_raw is not None else None,
                maximum=float(max_raw) if max_raw is not None else None,
                description=str(p_spec_raw.get("description", "")),
            )

    raw_safety = payload.get("safety", {})
    safety_obj = dict(raw_safety) if isinstance(raw_safety, Mapping) else {}
    max_int_raw = safety_obj.get("max_intensity")
    safety = PluginSafetySpec(
        deterministic=bool(safety_obj.get("deterministic", True)),
        thread_safe=bool(safety_obj.get("thread_safe", True)),
        allows_device_memory=bool(safety_obj.get("allows_device_memory", False)),
        max_intensity=float(max_int_raw) if max_int_raw is not None else None,
    )

    library_raw = plugin_obj.get("library")
    module_raw = plugin_obj.get("module")
    return PluginManifest(
        schema_version=1,
        plugin_id=plugin_id,
        name=name,
        version=version,
        author=author,
        kind=kind,
        runtime=runtime,
        entrypoint=entrypoint,
        library=str(library_raw) if library_raw is not None else None,
        module=str(module_raw) if module_raw is not None else None,
        description=str(plugin_obj.get("description", "")),
        abi_version=int(plugin_obj.get("abi_version", 1)),
        license=str(plugin_obj.get("license", "")),
        capabilities=capabilities,
        defaults=defaults,
        parameters=params_map,
        safety=safety,
        manifest_digest_sha256=compute_config_digest(payload),
        source_path=source_path,
    )


def load_plugin_manifest(
    path: str | Path,
    *,
    schemas_dir: Path | None = None,
) -> PluginManifest:
    """Load and validate a ``plugin.toml`` or ``plugin.json`` manifest file."""
    manifest_path = Path(path)
    if not manifest_path.is_file():
        raise KsharPluginError(f"Plugin manifest file not found: {manifest_path}")

    suffix = manifest_path.suffix.lower()
    parsed: Any = None
    try:
        if suffix == ".toml":
            with manifest_path.open("rb") as fh:
                parsed = tomllib.load(fh)
        elif suffix == ".json":
            parsed = json.loads(manifest_path.read_text(encoding="utf-8"))
        else:
            raise KsharPluginError(
                f"Unsupported manifest extension '{suffix}'; expected .toml or .json"
            )
    except (OSError, tomllib.TOMLDecodeError, json.JSONDecodeError) as exc:
        raise KsharPluginError(f"Failed to parse manifest '{manifest_path}': {exc}") from exc

    if not isinstance(parsed, Mapping):
        raise KsharPluginError(f"Plugin manifest '{manifest_path}' root must be a table/object")
    return parse_plugin_manifest(parsed, schemas_dir=schemas_dir, source_path=manifest_path)


def validate_runtime_parameters(
    manifest: PluginManifest,
    params: Mapping[str, Any] | None = None,
    *,
    intensity: float | None = None,
) -> dict[str, Any]:
    """Merge manifest defaults with runtime overrides and enforce declared parameter bounds."""
    if intensity is not None and (intensity < 0.0 or intensity > 1.0):
        raise KsharPluginError("Plugin intensity must be in [0.0, 1.0]")
    if (
        intensity is not None
        and manifest.safety.max_intensity is not None
        and intensity > manifest.safety.max_intensity
    ):
        raise KsharPluginError(
            f"Intensity {intensity} exceeds plugin '{manifest.plugin_id}' "
            f"safety.max_intensity={manifest.safety.max_intensity}"
        )

    merged: dict[str, Any] = dict(manifest.defaults)
    for key, spec in manifest.parameters.items():
        if key not in merged and spec.default is not None:
            merged[key] = spec.default
    if params:
        for key, val in params.items():
            merged[str(key)] = val

    for p_name, spec in manifest.parameters.items():
        if p_name not in merged:
            continue
        val = merged[p_name]
        if spec.param_type == "integer" and (isinstance(val, bool) or not isinstance(val, int)):
            raise KsharPluginError(f"Parameter '{p_name}' must be an integer")
        elif spec.param_type == "number" and (
            isinstance(val, bool) or not isinstance(val, (int, float))
        ):
            raise KsharPluginError(f"Parameter '{p_name}' must be numeric")
        elif spec.param_type == "string" and not isinstance(val, str):
            raise KsharPluginError(f"Parameter '{p_name}' must be a string")
        elif spec.param_type == "boolean" and not isinstance(val, bool):
            raise KsharPluginError(f"Parameter '{p_name}' must be a boolean")
        elif spec.param_type == "array" and not isinstance(val, (list, tuple)):
            raise KsharPluginError(f"Parameter '{p_name}' must be an array")

        if isinstance(val, (int, float)) and not isinstance(val, bool):
            fval = float(val)
            if spec.minimum is not None and fval < spec.minimum:
                raise KsharPluginError(
                    f"Parameter '{p_name}'={fval} is below minimum {spec.minimum}"
                )
            if spec.maximum is not None and fval > spec.maximum:
                raise KsharPluginError(
                    f"Parameter '{p_name}'={fval} exceeds maximum {spec.maximum}"
                )
    return merged


def discover_plugin_manifests(
    search_dirs: Sequence[Path],
    *,
    schemas_dir: Path | None = None,
) -> tuple[PluginManifest, ...]:
    """Scan ``search_dirs`` recursively for valid ``plugin.toml`` manifests sorted by ID."""
    found: dict[str, PluginManifest] = {}
    for root in search_dirs:
        if not root.is_dir():
            continue
        for manifest_file in sorted(root.rglob("plugin.toml")):
            manifest = load_plugin_manifest(manifest_file, schemas_dir=schemas_dir)
            if manifest.plugin_id in found:
                raise KsharPluginError(
                    f"Duplicate plugin_id '{manifest.plugin_id}' discovered at '{manifest_file}'"
                )
            found[manifest.plugin_id] = manifest
    return tuple(found[k] for k in sorted(found.keys()))
