# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""End-to-end tests for the unified `kshar` CLI subcommands and Python SDK API."""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

from kshar.cli import build_parser, main


def test_cli_version_info_and_doctor() -> None:
    parser, handlers = build_parser()
    expected_cmds = {
        "info",
        "doctor",
        "fault",
        "stress",
        "bench",
        "ml",
        "matrix",
        "repro",
        "plugin",
        "diff",
        "ui",
        "trace",
    }
    assert expected_cmds <= set(handlers.keys())
    assert parser.prog == "kshar"

    res = subprocess.run(
        [sys.executable, "-m", "kshar", "info", "--json"],
        check=True,
        capture_output=True,
        text=True,
    )
    info_doc = json.loads(res.stdout)
    assert info_doc["core_abi_version"] == 1
    assert "baseline_verification" in info_doc["profiles"]

    assert main(["doctor", "--json"]) == 0


def test_cli_fault_and_stress_and_bench(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    assert main(["fault", "--shape", "64", "--region", "exponent", "--count", "4", "--json"]) == 0
    out_fault = json.loads(capsys.readouterr().out)
    assert out_fault["total_elements"] == 64
    assert out_fault["elements_mutated"] == 4

    in_npy = tmp_path / "weights.npy"
    out_npy = tmp_path / "weights_mutated.npy"
    np.save(in_npy, np.ones(32, dtype=np.float32))
    assert main(["fault", "--input", str(in_npy), "--output", str(out_npy), "--count", "3"]) == 0
    _ = capsys.readouterr()
    assert out_npy.is_file()
    assert not np.array_equal(np.load(in_npy), np.load(out_npy))

    stress_args = [
        "stress",
        "--kind",
        "simd_throughput",
        "--threads",
        "1",
        "--max-iterations",
        "2048",
        "--json",
    ]
    assert main(stress_args) == 0
    stress_doc = json.loads(capsys.readouterr().out)
    assert stress_doc["kind"] == "simd_throughput"
    assert stress_doc["total_ops"] >= 2048

    bench_args = ["bench", "--threads", "1", "--max-iterations", "1024", "--roofline", "--json"]
    assert main(bench_args) == 0
    bench_doc = json.loads(capsys.readouterr().out)
    assert len(bench_doc["benchmarks"]) == 4
    assert bench_doc["roofline"]["peak_compute_gflops"] > 0.0


def test_cli_ml_matrix_repro_diff_ui_trace(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    ml_report = tmp_path / "ml_report.json"
    rc_ml = main(
        [
            "ml",
            "--trials",
            "3",
            "--count",
            "1",
            "--bit-regions",
            "--save-report",
            str(ml_report),
            "--json",
        ]
    )
    assert rc_ml == 0
    ml_doc = json.loads(capsys.readouterr().out)
    assert ml_doc["backend"] == "numpy"
    assert "bit_region_profile" in ml_doc
    assert ml_report.is_file()

    base_rep = tmp_path / "base.json"
    replay_bundle = tmp_path / "bundle.json"
    rc_mat = main(
        [
            "matrix",
            "--regions",
            "mantissa,exponent",
            "--counts",
            "1,2",
            "--trials",
            "4",
            "--save-report",
            str(base_rep),
            "--save-replay",
            str(replay_bundle),
            "--json",
        ]
    )
    assert rc_mat == 0
    _ = capsys.readouterr()
    assert base_rep.is_file() and replay_bundle.is_file()

    assert main(["repro", "--bundle", str(replay_bundle), "--json"]) == 0
    repro_doc = json.loads(capsys.readouterr().out)
    assert repro_doc["matched"] is True

    assert main(["diff", str(base_rep), str(base_rep), "--json"]) == 0
    diff_ok = json.loads(capsys.readouterr().out)
    assert diff_ok["passed"] is True

    regressed = json.loads(base_rep.read_text(encoding="utf-8"))
    regressed["hdr_summary"]["p99"] = float(regressed["hdr_summary"]["p99"]) * 4.0 + 100.0
    cand_rep = tmp_path / "cand.json"
    cand_rep.write_text(json.dumps(regressed), encoding="utf-8")
    assert main(["diff", str(base_rep), str(cand_rep), "--format", "markdown"]) == 1
    assert "FAIL" in capsys.readouterr().out

    assert main(["trace", "--input", str(ml_report), "--json"]) == 0
    trace_doc = json.loads(capsys.readouterr().out)
    assert trace_doc["campaign_id"] == "kshar.cli.ml_scan"

    assert main(["ui", "--report", str(ml_report)]) == 0
    assert "kshar.cli.ml_scan" in capsys.readouterr().out

    assert main(["ui", "--port", "0", "--json"]) == 0
    ui_doc = json.loads(capsys.readouterr().out)
    assert ui_doc["port"] > 0


def test_cli_plugin_lifecycle(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    assert main(["plugin", "list", "--json"]) == 0
    listed = json.loads(capsys.readouterr().out)
    assert len(listed["plugins"]) >= 2

    plug_dir = tmp_path / "cli_plug"
    rc_init = main(
        [
            "plugin",
            "init",
            str(plug_dir),
            "--id",
            "custom.cli_fault",
            "--name",
            "CLI Fault",
            "--json",
        ]
    )
    assert rc_init == 0
    _ = capsys.readouterr()

    assert main(["plugin", "verify", str(plug_dir), "--json"]) == 0
    assert json.loads(capsys.readouterr().out)["valid"] is True

    assert main(["plugin", "run", str(plug_dir), "--shape", "32", "--json"]) == 0
    run_doc = json.loads(capsys.readouterr().out)
    assert run_doc["plugin_id"] == "custom.cli_fault"
    assert run_doc["ops_completed"] >= 1
