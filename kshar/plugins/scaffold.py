# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Template generator scaffolding compliant Python and C++20 Kshar plugins."""

from __future__ import annotations

import textwrap
from pathlib import Path

from kshar.exceptions import KsharPluginError
from kshar.plugins.manifest import (
    VALID_PLUGIN_KINDS,
    validate_plugin_id,
    validate_plugin_semver,
)

_KIND_TO_BASE_CLASS: dict[str, tuple[str, str]] = {
    "fault_model": (
        "FaultModelPlugin",
        textwrap.dedent(
            """
                def apply_fault(
                    self, tensor: NDArray[Any], ctx: PluginContext
                ) -> PluginExecutionResult:
                    t0 = time.perf_counter_ns()
                    count = max(1, int(tensor.size * ctx.intensity)) if tensor.size > 0 else 0
                    elapsed = max(1, time.perf_counter_ns() - t0)
                    return PluginExecutionResult(
                        plugin_id=self.metadata.plugin_id,
                        kind=self.metadata.kind,
                        runtime="python",
                        ops_completed=count,
                        bytes_touched=int(tensor.nbytes),
                        elapsed_ns=elapsed,
                        digest=compute_array_digest_u64(tensor),
                    )
            """
        ).rstrip(),
    ),
    "stress_kernel": (
        "StressKernelPlugin",
        textwrap.dedent(
            """
                def run_stress(
                    self,
                    *,
                    threads: int,
                    duration_ms: int,
                    max_iterations: int,
                    ctx: PluginContext,
                ) -> PluginExecutionResult:
                    _ = (threads, duration_ms, ctx)
                    t0 = time.perf_counter_ns()
                    ops = max(1, max_iterations)
                    elapsed = max(1, time.perf_counter_ns() - t0)
                    return PluginExecutionResult(
                        plugin_id=self.metadata.plugin_id,
                        kind=self.metadata.kind,
                        runtime="python",
                        ops_completed=ops,
                        bytes_touched=0,
                        elapsed_ns=elapsed,
                        digest=ops,
                    )
            """
        ).rstrip(),
    ),
    "metric_probe": (
        "MetricProbePlugin",
        textwrap.dedent(
            """
                def evaluate_metric(
                    self,
                    baseline: NDArray[Any],
                    perturbed: NDArray[Any],
                    ctx: PluginContext,
                ) -> PluginExecutionResult:
                    _ = ctx
                    t0 = time.perf_counter_ns()
                    diff = np.linalg.norm(
                        perturbed.astype(np.float64) - baseline.astype(np.float64)
                    )
                    elapsed = max(1, time.perf_counter_ns() - t0)
                    return PluginExecutionResult(
                        plugin_id=self.metadata.plugin_id,
                        kind=self.metadata.kind,
                        runtime="python",
                        ops_completed=int(baseline.size),
                        bytes_touched=int(baseline.nbytes + perturbed.nbytes),
                        elapsed_ns=elapsed,
                        digest=compute_array_digest_u64(perturbed),
                        metric_value=float(diff),
                    )
            """
        ).rstrip(),
    ),
    "ml_hook": (
        "MlHookPlugin",
        textwrap.dedent(
            """
                def evaluate_model(
                    self, adapter: BaseModelAdapter, inputs: Any, ctx: PluginContext
                ) -> PluginExecutionResult:
                    _ = ctx
                    t0 = time.perf_counter_ns()
                    out = adapter.forward(inputs)
                    elapsed = max(1, time.perf_counter_ns() - t0)
                    return PluginExecutionResult(
                        plugin_id=self.metadata.plugin_id,
                        kind=self.metadata.kind,
                        runtime="python",
                        ops_completed=1,
                        bytes_touched=int(out.nbytes),
                        elapsed_ns=elapsed,
                        digest=compute_array_digest_u64(out),
                    )
            """
        ).rstrip(),
    ),
}


def _safe_module_stem(plugin_id: str) -> str:
    stem = "".join(ch if ch.isalnum() else "_" for ch in plugin_id.lower()).strip("_")
    return stem or "kshar_plugin"


def _write_guarded(path: Path, content: str, *, overwrite: bool) -> None:
    if path.exists() and not overwrite:
        raise KsharPluginError(f"Refusing to overwrite existing scaffold file: {path}")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


def scaffold_python_plugin(
    output_dir: str | Path,
    *,
    plugin_id: str,
    name: str,
    author: str = "Voxion Labs",
    kind: str = "fault_model",
    version: str = "0.1.0",
    description: str = "Custom Kshar Python plugin.",
    overwrite: bool = False,
) -> tuple[Path, Path]:
    """Generate a schema-valid ``plugin.toml`` and Python plugin module in ``output_dir``."""
    validate_plugin_id(plugin_id)
    validate_plugin_semver(version)
    if kind not in VALID_PLUGIN_KINDS:
        raise KsharPluginError(f"Unsupported plugin kind '{kind}'")

    out_root = Path(output_dir)
    stem = _safe_module_stem(plugin_id)
    module_filename = f"{stem}.py"
    toml_path = out_root / "plugin.toml"
    py_path = out_root / module_filename

    toml_content = textwrap.dedent(
        f"""\
        schema_version = 1

        [plugin]
        id = "{plugin_id}"
        name = "{name}"
        version = "{version}"
        author = "{author}"
        kind = "{kind}"
        runtime = "python"
        entrypoint = "create_plugin"
        module = "{module_filename}"
        description = "{description}"

        [defaults]
        threshold = 0.01

        [safety]
        deterministic = true
        thread_safe = true
        max_intensity = 1.0
        """
    )

    base_cls, method_block = _KIND_TO_BASE_CLASS[kind]
    indented_method = textwrap.indent(method_block, "    ")
    needs_np = kind == "metric_probe"
    needs_ndarray = kind in ("fault_model", "metric_probe")
    extra_imports = (
        "from kshar.ml.base_adapter import BaseModelAdapter" if kind == "ml_hook" else None
    )
    py_lines = [
        "# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.",
        "# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.",
        "",
        f'"""Kshar plugin implementation: {name}."""',
        "",
        "from __future__ import annotations",
        "",
        "import time",
        "from typing import Any" if kind != "metric_probe" else None,
        "",
        "import numpy as np" if needs_np else None,
        "from numpy.typing import NDArray" if needs_ndarray else None,
        "" if (needs_np or needs_ndarray) else None,
        extra_imports,
        "from kshar.plugins.base import (",
        f"    {base_cls},",
        "    PluginContext,",
        "    PluginExecutionResult,",
        "    PluginMetadata,",
        "    compute_array_digest_u64," if kind != "stress_kernel" else None,
        ")",
        "",
        "",
        f"class GeneratedPlugin({base_cls}):",
        f'    """{description}"""',
        "",
        "    _META = PluginMetadata(",
        f'        plugin_id="{plugin_id}",',
        f'        name="{name}",',
        f'        version="{version}",',
        f'        author="{author}",',
        f'        kind="{kind}",',
        f'        description="{description}",',
        "    )",
        "",
        "    @property",
        "    def metadata(self) -> PluginMetadata:",
        "        return self._META",
        "",
        indented_method,
        "",
        "",
        f"def create_plugin() -> {base_cls}:",
        '    """Plugin entrypoint factory invoked by kshar.plugins.PluginManager."""',
        "    return GeneratedPlugin()",
        "",
    ]
    py_content = "\n".join(line for line in py_lines if line is not None)

    _write_guarded(toml_path, toml_content, overwrite=overwrite)
    _write_guarded(py_path, py_content, overwrite=overwrite)
    return toml_path, py_path


def scaffold_cpp_plugin(
    output_dir: str | Path,
    *,
    plugin_id: str,
    name: str,
    author: str = "Voxion Labs",
    kind: str = "fault_model",
    version: str = "0.1.0",
    description: str = "Custom native C++20 Kshar plugin.",
    overwrite: bool = False,
) -> tuple[Path, Path, Path]:
    """Generate ``plugin.toml``, ``CMakeLists.txt``, and ``plugin.cpp`` for a native plugin."""
    validate_plugin_id(plugin_id)
    validate_plugin_semver(version)
    if kind not in ("fault_model", "stress_kernel"):
        raise KsharPluginError("Native C++20 scaffolds support 'fault_model' or 'stress_kernel'")

    out_root = Path(output_dir)
    stem = _safe_module_stem(plugin_id)
    toml_path = out_root / "plugin.toml"
    cmake_path = out_root / "CMakeLists.txt"
    cpp_path = out_root / "plugin.cpp"

    toml_content = textwrap.dedent(
        f"""\
        schema_version = 1

        [plugin]
        id = "{plugin_id}"
        name = "{name}"
        version = "{version}"
        author = "{author}"
        kind = "{kind}"
        runtime = "cpp20"
        entrypoint = "kshar_plugin_entry"
        library = "{stem}"
        description = "{description}"
        """
    )

    cmake_content = textwrap.dedent(
        f"""\
        cmake_minimum_required(VERSION 3.24)
        project({stem} LANGUAGES CXX)

        add_library({stem} MODULE plugin.cpp)
        target_compile_features({stem} PRIVATE cxx_std_20)
        set_target_properties({stem} PROPERTIES CXX_EXTENSIONS OFF)
        """
    )

    cpp_kind = (
        "kshar::plugins::PluginKind::FaultModel"
        if kind == "fault_model"
        else "kshar::plugins::PluginKind::StressKernel"
    )
    cpp_content = textwrap.dedent(
        f"""\
        // Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
        // Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

        #include "kshar/plugin_abi.hpp"

        #include <cstdint>

        namespace {{

        kshar::StatusCode execute_fault_impl(const kshar::plugins::PluginFaultRequest* req,
                                             kshar::plugins::PluginExecutionStats* out_stats) {{
            if (req == nullptr || out_stats == nullptr) {{
                return kshar::StatusCode::InvalidArgument;
            }}
            *out_stats = kshar::plugins::PluginExecutionStats{{}};
            return kshar::StatusCode::Ok;
        }}

        const kshar::plugins::PluginDescriptor kDescriptor{{
            .abi_magic = kshar::plugins::kPluginAbiMagic,
            .abi_version = kshar::plugins::kPluginAbiVersion,
            .struct_size = static_cast<std::uint32_t>(sizeof(kshar::plugins::PluginDescriptor)),
            .kind = {cpp_kind},
            .flags = 0U,
            .plugin_id = "{plugin_id}",
            .name = "{name}",
            .version = "{version}",
            .author = "{author}",
            .execute_fault = &execute_fault_impl,
            .execute_stress = nullptr,
            .shutdown = nullptr,
        }};

        }} // namespace

        extern "C" KSHAR_PLUGIN_EXPORT const kshar::plugins::PluginDescriptor*
        kshar_plugin_entry() noexcept {{
            return &kDescriptor;
        }}
        """
    )

    _write_guarded(toml_path, toml_content, overwrite=overwrite)
    _write_guarded(cmake_path, cmake_content, overwrite=overwrite)
    _write_guarded(cpp_path, cpp_content, overwrite=overwrite)
    return toml_path, cmake_path, cpp_path
