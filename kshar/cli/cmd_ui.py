# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""CLI subcommands for localhost telemetry UI server (`kshar ui`) and traces (`kshar trace`)."""

from __future__ import annotations

import argparse
import importlib
import json
import urllib.request
from collections.abc import Callable
from pathlib import Path
from typing import Any

from kshar.analytics import analyze_jitter, export_markdown_summary, histogram_from_hdr_summary
from kshar.api import KsharClient, ServerConfig, create_server
from kshar.exceptions import KsharValidationError


def _render_report_summary(report_path: Path) -> str:
    try:
        tui_dash = importlib.import_module("kshar.frontend.tui.dashboard")
        render_fn = getattr(tui_dash, "render_report_dashboard", None)
        if callable(render_fn):
            raw = json.loads(report_path.read_text(encoding="utf-8"))
            return str(render_fn(raw))
    except ImportError:
        pass
    return export_markdown_summary(report_path)


def _handle_ui(args: argparse.Namespace) -> int:
    if args.report is not None and not bool(args.serve):
        report_path = Path(args.report)
        if not report_path.is_file():
            raise KsharValidationError(f"Report file not found: {report_path}")
        print(_render_report_summary(report_path), end="")
        return 0

    with KsharClient() as client:
        srv_cfg = ServerConfig(
            host=str(args.host),
            port=int(args.port),
            allow_remote=bool(args.allow_remote),
            api_token=str(args.api_token) if args.api_token is not None else None,
        )
        srv = create_server(
            client,
            host=srv_cfg.host,
            port=srv_cfg.port,
            allow_remote=srv_cfg.allow_remote,
            api_token=srv_cfg.api_token,
        )
        with srv:
            if bool(args.json):
                print(
                    json.dumps(
                        {"base_url": srv.base_url, "host": srv.host, "port": srv.port},
                        indent=2,
                        sort_keys=True,
                    )
                )
            else:
                print(f"Kshar Telemetry Server listening on {srv.base_url}")
            if bool(args.serve):
                try:
                    srv.serve_forever()
                except KeyboardInterrupt:
                    print("Shutting down telemetry server.")
    return 0


def _handle_trace(args: argparse.Namespace) -> int:
    if args.events_url is not None:
        url = str(args.events_url).rstrip("/") + "/telemetry/events"
        with urllib.request.urlopen(url, timeout=5.0) as resp:
            payload = json.loads(resp.read().decode("utf-8"))
        if bool(args.json):
            print(json.dumps(payload, indent=2, sort_keys=True))
            return 0
        events = payload.get("events", [])
        print(f"Telemetry Stream Snapshot ({len(events)} event(s)):")
        for ev in events:
            print(
                f"  seq={ev.get('sequence_id')} kind={ev.get('kind')} "
                f"value={ev.get('value')} payload={ev.get('payload')}"
            )
        return 0

    if args.input is None:
        raise KsharValidationError(
            "kshar trace requires either --input <report.json> or --events-url"
        )

    in_path = Path(args.input)
    if not in_path.is_file():
        raise KsharValidationError(f"Trace/report JSON file not found: {in_path}")
    doc = json.loads(in_path.read_text(encoding="utf-8"))
    if not isinstance(doc, dict):
        raise KsharValidationError(f"Expected JSON object inside '{in_path}'")

    summary_out: dict[str, Any] = {
        "run_id": doc.get("run_id"),
        "campaign_id": doc.get("campaign_id"),
        "status": doc.get("status"),
    }
    hdr = doc.get("hdr_summary")
    if isinstance(hdr, dict) and int(hdr.get("total_count", 0)) > 0:
        q = histogram_from_hdr_summary(hdr)
        summary_out["hdr_quantiles_ns"] = {
            "count": q.count,
            "min": q.min_ns,
            "p50": q.p50_ns,
            "p95": q.p95_ns,
            "p99": q.p99_ns,
            "max": q.max_ns,
        }

    fault_latencies = [
        float(r["elapsed_ns"])
        for r in doc.get("fault_reports", [])
        if isinstance(r, dict) and "elapsed_ns" in r
    ]
    if fault_latencies:
        jrep = analyze_jitter(fault_latencies)
        summary_out["fault_jitter"] = {
            "samples": jrep.quantiles.count,
            "p50_ns": jrep.quantiles.p50_ns,
            "p99_ns": jrep.quantiles.p99_ns,
            "rfc3550_jitter_ns": jrep.smoothed_rfc3550_jitter_ns,
            "spikes": jrep.spike_count,
        }

    if bool(args.json):
        print(json.dumps(summary_out, indent=2, sort_keys=True))
        return 0

    print(
        f"Trace Summary: run={summary_out.get('run_id')} "
        f"campaign={summary_out.get('campaign_id')} status={summary_out.get('status')}"
    )
    if "hdr_quantiles_ns" in summary_out:
        hq = summary_out["hdr_quantiles_ns"]
        print(f"  HDR Latency: p50={hq['p50']:.1f}ns p95={hq['p95']:.1f}ns p99={hq['p99']:.1f}ns")
    if "fault_jitter" in summary_out:
        fj = summary_out["fault_jitter"]
        print(
            f"  Fault Jitter: n={fj['samples']} p50={fj['p50_ns']:.1f}ns "
            f"rfc3550={fj['rfc3550_jitter_ns']:.2f}ns spikes={fj['spikes']}"
        )
    return 0


def register_commands(
    subparsers: Any,
) -> dict[str, Callable[[argparse.Namespace], int]]:
    """Register ``kshar ui`` and ``kshar trace`` subcommands."""
    p_ui = subparsers.add_parser(
        "ui",
        help="Render a report view or launch the localhost telemetry API server.",
    )
    p_ui.add_argument("--report", help="Render summary dashboard for a saved report JSON.")
    p_ui.add_argument("--host", default="127.0.0.1", help="HTTP bind host.")
    p_ui.add_argument("--port", type=int, default=8765, help="HTTP bind port (0 for ephemeral).")
    p_ui.add_argument("--allow-remote", action="store_true", help="Permit non-loopback binding.")
    p_ui.add_argument("--api-token", help="Optional Bearer token for HTTP endpoints.")
    p_ui.add_argument("--serve", action="store_true", help="Block and serve HTTP requests.")
    p_ui.add_argument("--json", action="store_true", help="Emit server metadata JSON.")

    p_trace = subparsers.add_parser(
        "trace",
        help="Inspect HDR latency, jitter, or live HTTP telemetry stream snapshots.",
    )
    p_trace.add_argument("--input", help="Path to saved Kshar report JSON.")
    p_trace.add_argument("--events-url", help="Base URL of a running kshar telemetry server.")
    p_trace.add_argument("--json", action="store_true", help="Emit JSON output.")

    return {"ui": _handle_ui, "trace": _handle_trace}
