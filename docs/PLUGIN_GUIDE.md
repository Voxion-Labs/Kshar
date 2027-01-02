# Plugin Development Guide (C++20 C-ABI & Python SDK)

Kshar supports two extensible plugin models sharing validated metadata contracts:
1. **Native C++20 / C-ABI Shared Plugins** loaded via `kshar::plugins::PluginRegistry`.
2. **Python Plugins** subclassing `KsharPythonPlugin` via `kshar.plugins`.

---

## 1. Native C-ABI Plugins (`core/include/kshar/plugin_abi.hpp`)

Native plugins compile as shared libraries (`.so`, `.dylib`, `.dll`) exporting a single C
entrypoint symbol:

```cpp
extern "C" KSHAR_PLUGIN_EXPORT const kshar::plugins::PluginDescriptor* kshar_plugin_entry();
```

### Descriptor Contract & Validation Rules

`PluginDescriptor` defaults `magic = kPluginAbiMagic`, `struct_size = sizeof(PluginDescriptor)`,
`abi_major = kPluginAbiMajor`, and `abi_minor = kPluginAbiMinor`:

- `plugin_id`: Lowercase dotted identifier (`3..64` chars, alphanumeric/`.`, `_`, `-`, no
  consecutive dots, verified by `is_valid_plugin_id()`).
- `version`: Valid semantic version checked by `is_valid_semver()` (e.g., `"1.0.0"`).
- `kind`: `PluginKind::FaultModel`, `PluginKind::StressKernel`, or `PluginKind::MetricObserver`.
- Lifecycle hooks: `init_fn` and `shutdown_fn` must either **both** be non-null or **both**
  be `nullptr`.
- Entrypoints: `FaultModel` and `MetricObserver` require `fault_fn != nullptr`;
  `StressKernel` requires `stress_fn != nullptr`.

Malformed descriptors, reserved flags, or wire-serialized payloads smaller than
`kPluginSerializedHeaderBytes` (`32` bytes) fail with `StatusCode::PluginAbiMismatch` or
`StatusCode::InvalidArgument` (`validate_plugin_descriptor_bytes()`).

### Registering & Executing Native Plugins

```cpp
kshar::plugins::PluginRegistry registry;
std::string plugin_id;
std::string err;
const auto rc = kshar::plugins::load_native_plugin(
    registry, "/path/to/libmy_fault_plugin.so", &plugin_id, &err);
```

Execute via `registry.execute_fault(plugin_id, fault_req, stats)` or via standalone CLI:
```bash
./build/apps/kshar-cli/kshar-cli plugin /path/to/libmy_fault_plugin.so --kind fault --json
```

Reference native implementations live in:
- `plugins/cpp/exponent_fault_sample/`
- `plugins/cpp/cache_contention_sample/`

---

## 2. Python Plugins (`kshar/plugins/base.py`)

Python plugins inherit from `FaultModelPlugin`, `StressKernelPlugin`, or `KsharPythonPlugin`
and pair with a `plugin.toml` manifest conforming to `schemas/plugin_manifest_v1.schema.json`.

### Minimal Fault-Model Example

```python
from __future__ import annotations
from typing import Any
from numpy.typing import NDArray
from kshar.plugins.base import (
    FaultModelPlugin,
    PluginContext,
    PluginExecutionResult,
    PluginMetadata,
    compute_array_digest_u64,
)

class CustomMaskPlugin(FaultModelPlugin):
    @property
    def metadata(self) -> PluginMetadata:
        return PluginMetadata(
            plugin_id="acme.custom_mask",
            name="Custom Mask Fault",
            version="0.1.0",
            author="Voxion Labs",
            kind="fault_model",
        )

    def apply_fault(self, tensor: NDArray[Any], ctx: PluginContext) -> PluginExecutionResult:
        return PluginExecutionResult(
            plugin_id=self.metadata.plugin_id,
            kind=self.metadata.kind,
            runtime="python",
            ops_completed=int(tensor.size),
            bytes_touched=int(tensor.nbytes),
            elapsed_ns=0,
            digest=compute_array_digest_u64(tensor),
        )
```

### Plugin CLI Workflow

```bash
# Scaffold a new plugin directory with manifest and boilerplate
kshar plugin init ./my_plugin --id acme.custom_mask --name "Custom Mask"

# Validate plugin.toml schema and Python class contract
kshar plugin verify ./my_plugin --json

# List discovered plugins across search paths
kshar plugin list --dirs ./plugins/python --json

# Execute against a synthetic tensor
kshar plugin run ./my_plugin --shape 2,64 --dtype float32
```

Reference Python plugins live in:
- `plugins/python/kv_cache_perturbation.py`
- `plugins/python/drift_threshold_metric.py`
