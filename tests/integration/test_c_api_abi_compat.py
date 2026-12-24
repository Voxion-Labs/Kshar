# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""ABI layout and enum parity verification for core/include/kshar/kshar_c_api.h."""

from __future__ import annotations

import ctypes
import os
import re
from pathlib import Path

import pytest

import kshar


class _SeedKeyCT(ctypes.Structure):
    _fields_ = [
        ("campaign_seed", ctypes.c_uint64),
        ("run_id", ctypes.c_uint64),
        ("worker_id", ctypes.c_uint32),
        ("op_id", ctypes.c_uint32),
    ]


class _TensorViewCT(ctypes.Structure):
    _fields_ = [
        ("data", ctypes.c_void_p),
        ("shape", ctypes.c_int64 * 8),
        ("byte_strides", ctypes.c_int64 * 8),
        ("dtype", ctypes.c_uint8),
        ("ndim", ctypes.c_uint8),
        ("writable", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8 * 5),
    ]


class _FaultReportCT(ctypes.Structure):
    _fields_ = [
        ("status", ctypes.c_int32),
        ("reserved", ctypes.c_uint32),
        ("total_elements", ctypes.c_uint64),
        ("elements_mutated", ctypes.c_uint64),
        ("bits_flipped", ctypes.c_uint64),
        ("nan_inf_induced", ctypes.c_uint64),
        ("subnormals_induced", ctypes.c_uint64),
        ("elapsed_ns", ctypes.c_uint64),
    ]


class _HdrSummaryCT(ctypes.Structure):
    _fields_ = [
        ("total_count", ctypes.c_uint64),
        ("min_value", ctypes.c_uint64),
        ("max_value", ctypes.c_uint64),
        ("mean", ctypes.c_double),
        ("stddev", ctypes.c_double),
        ("p50", ctypes.c_double),
        ("p95", ctypes.c_double),
        ("p99", ctypes.c_double),
        ("p99_9", ctypes.c_double),
        ("p99_99", ctypes.c_double),
    ]


class _TopologyCT(ctypes.Structure):
    _fields_ = [
        ("logical_cores", ctypes.c_uint32),
        ("physical_cores", ctypes.c_uint32),
        ("numa_nodes", ctypes.c_uint32),
        ("page_size_bytes", ctypes.c_uint32),
        ("cache_line_bytes", ctypes.c_uint32),
        ("has_avx2", ctypes.c_uint8),
        ("has_neon", ctypes.c_uint8),
        ("reserved", ctypes.c_uint16),
        ("total_ram_bytes", ctypes.c_uint64),
        ("l1d_bytes", ctypes.c_uint64),
        ("l2_bytes", ctypes.c_uint64),
        ("l3_bytes", ctypes.c_uint64),
        ("arch_name", ctypes.c_char * 32),
        ("os_name", ctypes.c_char * 32),
    ]


@pytest.mark.integration
def test_c_api_header_and_struct_abi_parity() -> None:
    repo_root = Path(__file__).resolve().parent.parent.parent
    core_module = kshar.require_core()
    header_path = repo_root / "core" / "include" / "kshar" / "kshar_c_api.h"
    header_text = header_path.read_text(encoding="utf-8")

    assert "#define KSHAR_C_API_VERSION 1U" in header_text
    assert "#define KSHAR_C_MAX_TENSOR_DIMS 8U" in header_text
    assert "KSHAR_C_EXTERN_BEGIN" in header_text
    assert "KSHAR_C_EXTERN_END" in header_text

    # Verify ctypes C-ABI struct sizes match strict fixed-padding wire expectations.
    assert ctypes.sizeof(_SeedKeyCT) == 24
    assert ctypes.sizeof(_FaultReportCT) == 56
    assert ctypes.sizeof(_HdrSummaryCT) == 80
    assert ctypes.sizeof(_TopologyCT) == 120
    ptr_sz = ctypes.sizeof(ctypes.c_void_p)
    assert ctypes.sizeof(_TensorViewCT) == ptr_sz + (8 * 8) + (8 * 8) + 8

    # Verify C enum numeric values align with C++20 nanobind StatusCode & DType bindings.
    c_status_pairs = {
        "KSHAR_STATUS_OK": int(core_module.StatusCode.OK.value),
        "KSHAR_STATUS_INVALID_ARGUMENT": int(core_module.StatusCode.INVALID_ARGUMENT.value),
        "KSHAR_STATUS_CORRUPT_TRACE": int(core_module.StatusCode.CORRUPT_TRACE.value),
        "KSHAR_STATUS_PLUGIN_ABI_MISMATCH": int(core_module.StatusCode.PLUGIN_ABI_MISMATCH.value),
        "KSHAR_STATUS_INTERNAL_ERROR": int(core_module.StatusCode.INTERNAL_ERROR.value),
    }
    for name, expected_val in c_status_pairs.items():
        match = re.search(rf"{name}\s*=\s*(\d+)", header_text)
        assert match is not None, f"Missing {name} in kshar_c_api.h"
        assert int(match.group(1)) == expected_val

    c_dtype_pairs = {
        "KSHAR_DTYPE_FLOAT64": int(core_module.DType.FLOAT64.value),
        "KSHAR_DTYPE_FLOAT32": int(core_module.DType.FLOAT32.value),
        "KSHAR_DTYPE_FLOAT16": int(core_module.DType.FLOAT16.value),
        "KSHAR_DTYPE_BFLOAT16": int(core_module.DType.BFLOAT16.value),
        "KSHAR_DTYPE_UINT8": int(core_module.DType.UINT8.value),
    }
    for name, expected_val in c_dtype_pairs.items():
        match = re.search(rf"{name}\s*=\s*(\d+)", header_text)
        assert match is not None, f"Missing {name} in kshar_c_api.h"
        assert int(match.group(1)) == expected_val


@pytest.mark.integration
def test_c_api_shared_lib_if_configured() -> None:
    lib_path_raw = os.environ.get("KSHAR_C_API_LIB", "").strip()
    if not lib_path_raw:
        return
    lib = ctypes.CDLL(lib_path_raw)
    lib.kshar_c_api_version.restype = ctypes.c_uint32
    lib.kshar_version_string.restype = ctypes.c_char_p
    lib.kshar_probe_topology.argtypes = [ctypes.POINTER(_TopologyCT)]
    lib.kshar_probe_topology.restype = ctypes.c_int32

    assert lib.kshar_c_api_version() == 1
    assert lib.kshar_version_string()
    topo = _TopologyCT()
    assert lib.kshar_probe_topology(ctypes.byref(topo)) == 0
    assert topo.logical_cores >= 1
