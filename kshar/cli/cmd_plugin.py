# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommands for plugin discovery, scaffolding, verification, and execution."""

from __future__ import annotations

import argparse
import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

from kshar.api import KsharClient, PluginInvokeRequest
from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharPluginError, KsharValidationError
from kshar.plugins import (
    PluginManager,
    discover_plugin_manifests,
    load_plugin_manifest,
    scaffold_cpp_plugin,
    scaffold_python_plugin,
)


def _handle_plugin_init(args: argparse.Namespace) -> int:
    out_dir = Path(args.output_dir)
    paths: tuple[Path, ...]
    if str(args.runtime) == "cpp20":
        paths = scaffold_cpp_plugin(
            out_dir,
            plugin_id=str(args.id),
            name=str(args.name),
            author=str(args.author),
            kind=str(args.kind),
            version=str(args.plugin_version),
            overwrite=bool(args.overwrite),
        )
    else:
        paths = scaffold_python_plugin(
            out_dir,
            plugin_id=str(args.id),
            name=str(args.name),
            author=str(args.author),
            kind=str(args.kind),
            version=str(args.plugin_version),
            overwrite=bool(args.overwrite),
        )

    payload = {
        "plugin_id": str(args.id),
        "runtime": str(args.runtime),
        "files": [str(p) for p in paths],
    }
    if bool(args.json):
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0
    print(f"Scaffolded plugin '{args.id}' ({args.runtime}) in {out_dir}:")
    for p in paths:
        print(f"  - {p}")
    return 0


def _handle_plugin_verify(args: argparse.Namespace) -> int:
    target = Path(args.path)
    if not target.exists():
        raise KsharValidationError(f"Plugin path not found: {target}")

    manifest = None
    manifest_file = target / "plugin.toml" if target.is_dir() else target
    if manifest_file.suffix.lower() in (".toml", ".json"):
        manifest = load_plugin_manifest(manifest_file)

    loaded_runtime = manifest.runtime if manifest is not None else "python"
    loaded_id = manifest.plugin_id if manifest is not None else target.stem
    loaded_kind = manifest.kind if manifest is not None else "unknown"

    if target.suffix.lower() == ".py" or (manifest is not None and manifest.runtime == "python"):
        with PluginManager() as mgr:
            info = mgr.load_python(target)
            loaded_id = info.plugin_id
            loaded_kind = info.kind
            loaded_runtime = info.runtime

    payload = {
        "valid": True,
        "plugin_id": loaded_id,
        "kind": loaded_kind,
        "runtime": loaded_runtime,
    }
    if bool(args.json):
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0
    print(f"Plugin Verified: id={loaded_id}, kind={loaded_kind}, runtime={loaded_runtime}")
    return 0


def _handle_plugin_list(args: argparse.Namespace) -> int:
    repo_plugins = Path(__file__).resolve().parent.parent.parent / "plugins"
    if args.dirs is not None:
        dirs = [Path(d.strip()) for d in str(args.dirs).split(",") if d.strip()]
    else:
        dirs = [repo_plugins]

    manifests = discover_plugin_manifests(dirs)
    items = [
        {
            "plugin_id": m.plugin_id,
            "name": m.name,
            "version": m.version,
            "kind": m.kind,
            "runtime": m.runtime,
            "source_path": str(m.source_path) if m.source_path else None,
        }
        for m in manifests
    ]
    if bool(args.json):
        print(json.dumps({"plugins": items}, indent=2, sort_keys=True))
        return 0

    print(f"Discovered {len(items)} plugin manifest(s):")
    for item in items:
        prefix = f"  {item['plugin_id']:<34} {item['kind']:<14}"
        print(f"{prefix} {item['runtime']:<8} v{item['version']}")
    return 0


def _handle_plugin_run(args: argparse.Namespace) -> int:
    raw_params = json.loads(args.params) if args.params else {}
    if not isinstance(raw_params, dict):
        raise KsharPluginError("--params must decode to a JSON object")

    shape = tuple(int(x.strip()) for x in str(args.shape).split(",") if x.strip())
    if not shape:
        raise KsharValidationError("--shape must be non-empty")

    with KsharClient() as client:
        target_path = Path(args.target)
        if target_path.exists():
            info = client.plugins.load_python(target_path)
            plugin_id = info.plugin_id
            kind = info.kind
        else:
            raise KsharValidationError(f"Plugin file/directory not found: {target_path}")

        req = PluginInvokeRequest(
            plugin_id=plugin_id,
            kind=kind,
            seed=int(args.seed, 0),
            intensity=float(args.intensity),
            params=raw_params,
            tensor_shape=shape,
            tensor_dtype=str(args.dtype),
            threads=int(args.threads),
            duration_ms=int(args.duration_ms),
            max_iterations=int(args.max_iterations),
        )
        resp = client.invoke_plugin(req)

    if bool(args.json):
        print(json.dumps(resp.to_dict(), indent=2, sort_keys=True))
        return 0

    print(
        f"Plugin Executed: id={resp.plugin_id}, kind={resp.kind}, "
        f"ops={resp.ops_completed}, metric={resp.metric_value:.6g}, "
        f"elapsed={resp.elapsed_ns}ns"
    )
    return 0


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register ``kshar plugin <init|verify|list|run>`` subcommands."""
    p_plugin = subparsers.add_parser(
        "plugin",
        help="Scaffold, verify, list, and execute Kshar plugins.",
    )
    plug_subs = p_plugin.add_subparsers(dest="plugin_command", metavar="<action>")

    p_init = plug_subs.add_parser("init", help="Scaffold a Python or C++20 plugin template.")
    p_init.add_argument("output_dir", help="Target directory for scaffolded files.")
    p_init.add_argument("--id", required=True, help="Canonical dotted plugin id.")
    p_init.add_argument("--name", required=True, help="Human-readable plugin name.")
    p_init.add_argument("--author", default="Voxion Labs", help="Author metadata.")
    p_init.add_argument(
        "--kind",
        default="fault_model",
        choices=("fault_model", "stress_kernel", "metric_probe", "ml_hook"),
        help="Plugin behavioral kind.",
    )
    p_init.add_argument("--runtime", default="python", choices=("python", "cpp20"))
    p_init.add_argument(
        "--version",
        dest="plugin_version",
        default="0.1.0",
        help="Strict MAJOR.MINOR.PATCH semver.",
    )
    p_init.add_argument("--overwrite", action="store_true", help="Overwrite existing files.")
    p_init.add_argument("--json", action="store_true", help="Emit JSON output.")

    p_ver = plug_subs.add_parser("verify", help="Verify plugin manifest and Python entrypoint.")
    p_ver.add_argument("path", help="Path to plugin.toml, directory, or Python plugin module.")
    p_ver.add_argument("--json", action="store_true", help="Emit JSON output.")

    p_list = plug_subs.add_parser("list", help="List plugin manifests across search directories.")
    p_list.add_argument("--dirs", help="Comma-separated search directories.")
    p_list.add_argument("--json", action="store_true", help="Emit JSON output.")

    p_run = plug_subs.add_parser("run", help="Load and execute a Python plugin file/directory.")
    p_run.add_argument("target", help="Path to .py plugin file or plugin directory.")
    p_run.add_argument("--shape", default="256", help="Tensor shape, e.g. '2,4,8,8'.")
    p_run.add_argument("--dtype", default="float32", choices=("float32", "float64"))
    p_run.add_argument("--intensity", type=float, default=1.0, help="Intensity [0, 1].")
    p_run.add_argument("--threads", type=int, default=1, help="Threads for stress plugins.")
    p_run.add_argument("--duration-ms", type=int, default=20, help="Duration bound (ms).")
    p_run.add_argument("--max-iterations", type=int, default=1024, help="Iteration cap.")
    p_run.add_argument("--params", help="Optional JSON object string of plugin parameters.")
    p_run.add_argument("--seed", default=str(DEFAULT_SEED), help="Deterministic seed.")
    p_run.add_argument("--json", action="store_true", help="Emit JSON output.")

    def _dispatch_plugin(args: argparse.Namespace) -> int:
        action = getattr(args, "plugin_command", None)
        action_map: dict[str, Callable[[argparse.Namespace], int]] = {
            "init": _handle_plugin_init,
            "verify": _handle_plugin_verify,
            "list": _handle_plugin_list,
            "run": _handle_plugin_run,
        }
        if action not in action_map:
            p_plugin.print_help()
            return 0
        return action_map[str(action)](args)

    return {"plugin": _dispatch_plugin}
