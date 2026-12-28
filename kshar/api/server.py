# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Localhost HTTP JSON control plane and SSE telemetry server (pure Python stdlib)."""

from __future__ import annotations

import hmac
import ipaddress
import json
import threading
import time
from collections import deque
from collections.abc import Callable, Mapping
from dataclasses import dataclass
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, cast
from urllib.parse import parse_qs, urlparse

from kshar import core_available, require_core
from kshar.api.schemas import (
    CampaignRunRequest,
    DiffRequest,
    ErrorResponse,
    FaultRequest,
    PluginInvokeRequest,
    StressRequest,
    TelemetryEventPayload,
)
from kshar.api.sdk import KsharClient
from kshar.exceptions import (
    KsharBufferError,
    KsharConfigError,
    KsharError,
    KsharPluginError,
    KsharValidationError,
)


def _monotonic_ns() -> int:
    if core_available():
        return int(require_core().monotonic_ns())
    return time.monotonic_ns()


def _is_loopback_host(host: str) -> bool:
    clean = host.strip().lower()
    if clean in ("localhost", ""):
        return True
    try:
        return ipaddress.ip_address(clean).is_loopback
    except ValueError:
        return False


@dataclass(frozen=True, slots=True)
class ServerConfig:
    """Configuration bounds for ``KsharTelemetryServer``."""

    host: str = "127.0.0.1"
    port: int = 8765
    allow_remote: bool = False
    api_token: str | None = None
    max_body_bytes: int = 2 * 1024 * 1024
    max_events: int = 4096
    quiet_logs: bool = True

    def __post_init__(self) -> None:
        if self.port < 0 or self.port > 65535:
            raise KsharConfigError("port must be within [0, 65535]")
        if not self.allow_remote and not _is_loopback_host(self.host):
            raise KsharConfigError(
                f"Refusing non-loopback bind host '{self.host}' unless allow_remote=True"
            )
        if self.max_body_bytes <= 0:
            raise KsharConfigError("max_body_bytes must be > 0")
        if self.max_events < 16:
            raise KsharConfigError("max_events must be >= 16")


class TelemetryEventHub:
    """Thread-safe bounded ring store for live localhost telemetry frames."""

    def __init__(self, max_events: int = 4096) -> None:
        self._lock = threading.Lock()
        self._cond = threading.Condition(self._lock)
        self._events: deque[TelemetryEventPayload] = deque(maxlen=max_events)
        self._next_seq = 1

    def publish(
        self,
        *,
        kind: str,
        severity: str = "info",
        worker_id: int = 0,
        value: float = 0.0,
        payload: Mapping[str, Any] | None = None,
    ) -> TelemetryEventPayload:
        """Append a timestamped event frame and notify SSE subscribers."""
        with self._cond:
            event = TelemetryEventPayload(
                timestamp_ns=_monotonic_ns(),
                kind=kind,
                severity=severity,
                worker_id=worker_id,
                sequence_id=self._next_seq,
                value=float(value),
                payload=dict(payload) if payload is not None else {},
            )
            self._next_seq += 1
            self._events.append(event)
            self._cond.notify_all()
            return event

    def snapshot(self, *, since_seq: int = 0, limit: int = 256) -> list[TelemetryEventPayload]:
        """Return buffered events with ``sequence_id > since_seq`` up to ``limit``."""
        bounded_limit = max(1, min(limit, 4096))
        with self._lock:
            matching = [ev for ev in self._events if ev.sequence_id > since_seq]
        return matching[-bounded_limit:]

    def wait_next(self, *, last_seq: int, timeout_sec: float = 0.5) -> list[TelemetryEventPayload]:
        """Wait briefly for newly published frames with ``sequence_id > last_seq``."""
        with self._cond:
            matching = [ev for ev in self._events if ev.sequence_id > last_seq]
            if not matching:
                self._cond.wait(timeout=timeout_sec)
                matching = [ev for ev in self._events if ev.sequence_id > last_seq]
            return matching


class _ServerState:
    """Shared thread-safe runtime state held by ``KsharHttpServer``."""

    def __init__(self, client: KsharClient, config: ServerConfig) -> None:
        self.client = client
        self.config = config
        self.hub = TelemetryEventHub(max_events=config.max_events)
        self.lock = threading.Lock()
        self.last_report: dict[str, Any] | None = None


class _KsharHttpServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(
        self,
        server_address: tuple[str, int],
        handler_cls: type[BaseHTTPRequestHandler],
        state: _ServerState,
    ) -> None:
        self.state = state
        super().__init__(server_address, handler_cls)


class _PayloadTooLargeError(KsharValidationError):
    """Internal marker raised when HTTP Content-Length exceeds ServerConfig.max_body_bytes."""


class _KsharRequestHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    @property
    def _state(self) -> _ServerState:
        return cast(_KsharHttpServer, self.server).state

    def log_message(self, format: str, *args: Any) -> None:
        if not self._state.config.quiet_logs:
            super().log_message(format, *args)

    def _send_bytes(self, status: HTTPStatus, content_type: str, body: bytes) -> None:
        self.send_response(int(status))
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(body)

    def _send_json(self, status: HTTPStatus, payload: Any) -> None:
        if hasattr(payload, "to_dict"):
            data = payload.to_dict()
        else:
            data = payload
        encoded = (json.dumps(data, sort_keys=True) + "\n").encode("utf-8")
        self._send_bytes(status, "application/json; charset=utf-8", encoded)

    def _send_error(self, status: HTTPStatus, code: str, message: str) -> None:
        self._send_json(status, ErrorResponse(error=message, code=code))

    def _check_auth(self) -> bool:
        expected = self._state.config.api_token
        if expected is None:
            return True
        auth_header = self.headers.get("Authorization", "")
        prefix = "Bearer "
        if not auth_header.startswith(prefix):
            return False
        provided = auth_header[len(prefix) :]
        return hmac.compare_digest(provided, expected)

    def _read_json_body(self) -> dict[str, Any]:
        raw_len = self.headers.get("Content-Length")
        if raw_len is None:
            raise KsharValidationError("Missing Content-Length header")
        try:
            length = int(raw_len)
        except ValueError as exc:
            raise KsharValidationError("Invalid Content-Length header") from exc
        if length < 0:
            raise KsharValidationError("Negative Content-Length header")
        if length > self._state.config.max_body_bytes:
            raise _PayloadTooLargeError(
                f"Request body {length} bytes exceeds limit {self._state.config.max_body_bytes}"
            )
        raw_bytes = self.rfile.read(length) if length > 0 else b"{}"
        try:
            parsed = json.loads(raw_bytes.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise KsharValidationError(f"Malformed JSON request body: {exc}") from exc
        if not isinstance(parsed, dict):
            raise KsharValidationError("JSON request body must be an object")
        return dict(parsed)

    def _handle_sse_stream(self, query: dict[str, list[str]]) -> None:
        raw_since = query.get("since_seq", ["0"])[0]
        raw_max = query.get("max_events", ["10"])[0]
        try:
            last_seq = max(0, int(raw_since))
            max_events = max(1, min(int(raw_max), 1000))
        except ValueError:
            self._send_error(HTTPStatus.BAD_REQUEST, "validation_error", "Invalid SSE query param")
            return

        self.send_response(int(HTTPStatus.OK))
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()

        sent = 0
        initial = self._state.hub.snapshot(since_seq=last_seq, limit=max_events)
        for ev in initial:
            frame = f"id: {ev.sequence_id}\nevent: {ev.kind}\ndata: {ev.to_json()}\n\n"
            self.wfile.write(frame.encode("utf-8"))
            self.wfile.flush()
            last_seq = ev.sequence_id
            sent += 1
            if sent >= max_events:
                return

        if sent < max_events:
            more = self._state.hub.wait_next(last_seq=last_seq, timeout_sec=0.25)
            for ev in more:
                frame = f"id: {ev.sequence_id}\nevent: {ev.kind}\ndata: {ev.to_json()}\n\n"
                self.wfile.write(frame.encode("utf-8"))
                self.wfile.flush()
                sent += 1
                if sent >= max_events:
                    break

    def _dispatch_get(self, path: str, query: dict[str, list[str]]) -> None:
        client = self._state.client
        if path == "/health":
            self._send_json(HTTPStatus.OK, client.health())
            return
        if path == "/system":
            self._send_json(HTTPStatus.OK, client.system_info())
            return
        if path == "/profiles":
            self._send_json(HTTPStatus.OK, {"profiles": list(client.list_profiles())})
            return
        if path == "/plugins":
            self._send_json(HTTPStatus.OK, client.list_plugins())
            return
        if path == "/telemetry/events":
            since_seq = int(query.get("since_seq", ["0"])[0])
            limit = int(query.get("limit", ["128"])[0])
            snaps = self._state.hub.snapshot(since_seq=since_seq, limit=limit)
            events = [ev.to_dict() for ev in snaps]
            self._send_json(HTTPStatus.OK, {"events": events})
            return
        if path == "/telemetry/stream":
            self._handle_sse_stream(query)
            return
        if path == "/metrics":
            with self._state.lock:
                last_rep = self._state.last_report
            if last_rep is not None:
                text = client.export_report(last_rep, fmt="prometheus")
            else:
                health = client.health()
                up_val = 1 if health.core_available else 0
                text = (
                    "# HELP kshar_core_available Native C++20 extension availability.\n"
                    "# TYPE kshar_core_available gauge\n"
                    f"kshar_core_available {up_val}\n"
                )
            self._send_bytes(
                HTTPStatus.OK, "text/plain; version=0.0.4; charset=utf-8", text.encode("utf-8")
            )
            return
        self._send_error(HTTPStatus.NOT_FOUND, "not_found", f"Unknown GET endpoint: {path}")

    def _dispatch_post(self, path: str, body: dict[str, Any]) -> None:
        client = self._state.client
        hub = self._state.hub

        if path == "/fault":
            resp = client.run_fault_request(FaultRequest.from_dict(body))
            hub.publish(
                kind="fault_injection",
                value=float(resp.bits_flipped),
                payload={"dtype": resp.dtype, "elements_mutated": resp.elements_mutated},
            )
            self._send_json(HTTPStatus.OK, resp)
            return
        if path == "/stress":
            resp_s = client.run_stress(StressRequest.from_dict(body))
            hub.publish(
                kind="stress_benchmark",
                value=float(resp_s.ops_per_sec),
                payload={"stress_kind": resp_s.kind, "threads": resp_s.threads_used},
            )
            self._send_json(HTTPStatus.OK, resp_s)
            return
        if path == "/campaigns/run":
            resp_c = client.run_campaign_request(CampaignRunRequest.from_dict(body))
            with self._state.lock:
                self._state.last_report = dict(resp_c.report)
            hub.publish(
                kind="campaign_completed",
                value=resp_c.duration_ms,
                payload={"campaign_id": resp_c.campaign_id, "run_id": resp_c.run_id},
            )
            self._send_json(HTTPStatus.OK, resp_c)
            return
        if path == "/diff":
            resp_d = client.diff_request(DiffRequest.from_dict(body))
            hub.publish(
                kind="regression_diff",
                severity="info" if resp_d.passed else "warning",
                value=float(resp_d.regressions_count),
                payload={"passed": resp_d.passed},
            )
            self._send_json(HTTPStatus.OK, resp_d)
            return
        if path == "/plugins/invoke":
            resp_p = client.invoke_plugin(PluginInvokeRequest.from_dict(body))
            hub.publish(
                kind="plugin_invoked",
                value=float(resp_p.ops_completed),
                payload={"plugin_id": resp_p.plugin_id, "kind": resp_p.kind},
            )
            self._send_json(HTTPStatus.OK, resp_p)
            return
        self._send_error(HTTPStatus.NOT_FOUND, "not_found", f"Unknown POST endpoint: {path}")

    def _run_guarded(self, action: Callable[[], None]) -> None:
        try:
            action()
        except _PayloadTooLargeError as exc:
            self._send_error(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "payload_too_large", str(exc))
        except (KsharValidationError, KsharConfigError, ValueError) as exc:
            self._send_error(HTTPStatus.BAD_REQUEST, "validation_error", str(exc))
        except KsharBufferError as exc:
            self._send_error(HTTPStatus.UNPROCESSABLE_ENTITY, "buffer_error", str(exc))
        except KsharPluginError as exc:
            self._send_error(HTTPStatus.BAD_REQUEST, "plugin_error", str(exc))
        except KsharError as exc:
            self._send_error(HTTPStatus.INTERNAL_SERVER_ERROR, "kshar_error", str(exc))

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        if parsed.path != "/health" and not self._check_auth():
            self._send_error(HTTPStatus.UNAUTHORIZED, "unauthorized", "Invalid or missing token")
            return
        query = parse_qs(parsed.query)
        self._run_guarded(lambda: self._dispatch_get(parsed.path, query))

    def do_POST(self) -> None:
        if not self._check_auth():
            self._send_error(HTTPStatus.UNAUTHORIZED, "unauthorized", "Invalid or missing token")
            return
        parsed = urlparse(self.path)

        def _exec() -> None:
            body = self._read_json_body()
            self._dispatch_post(parsed.path, body)

        self._run_guarded(_exec)


class KsharTelemetryServer:
    """Managed localhost HTTP JSON and SSE server exposing ``KsharClient`` operations."""

    def __init__(
        self,
        client: KsharClient | None = None,
        *,
        config: ServerConfig | None = None,
    ) -> None:
        self._owns_client = client is None
        self._client = client if client is not None else KsharClient()
        self._config = config if config is not None else ServerConfig()
        self._state = _ServerState(self._client, self._config)
        self._httpd = _KsharHttpServer(
            (self._config.host, self._config.port),
            _KsharRequestHandler,
            self._state,
        )
        self._thread: threading.Thread | None = None

    @property
    def host(self) -> str:
        """Bound interface IP or hostname."""
        return str(self._httpd.server_address[0])

    @property
    def port(self) -> int:
        """Actual bound TCP port (resolves ephemeral ``port=0`` assignments)."""
        return int(self._httpd.server_address[1])

    @property
    def base_url(self) -> str:
        """HTTP base URL for local client requests."""
        return f"http://{self.host}:{self.port}"

    @property
    def hub(self) -> TelemetryEventHub:
        """Live telemetry ring buffer hub backing ``/telemetry/*`` endpoints."""
        return self._state.hub

    def start(self) -> KsharTelemetryServer:
        """Start serving HTTP requests in a background daemon thread."""
        if self._thread is not None and self._thread.is_alive():
            return self
        self._thread = threading.Thread(
            target=self._httpd.serve_forever,
            name="kshar-telemetry-http",
            daemon=True,
        )
        self._thread.start()
        return self

    def serve_forever(self) -> None:
        """Block and serve HTTP requests on the calling thread until ``stop()``."""
        self._httpd.serve_forever()

    def stop(self) -> None:
        """Gracefully shut down the HTTP server socket and worker thread."""
        self._httpd.shutdown()
        self._httpd.server_close()
        if self._thread is not None:
            self._thread.join(timeout=5.0)
            self._thread = None
        if self._owns_client:
            self._client.close()

    def __enter__(self) -> KsharTelemetryServer:
        return self.start()

    def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        self.stop()


def create_server(
    client: KsharClient | None = None,
    *,
    host: str = "127.0.0.1",
    port: int = 8765,
    allow_remote: bool = False,
    api_token: str | None = None,
) -> KsharTelemetryServer:
    """Construct a configured ``KsharTelemetryServer`` instance."""
    cfg = ServerConfig(
        host=host,
        port=port,
        allow_remote=allow_remote,
        api_token=api_token,
    )
    return KsharTelemetryServer(client=client, config=cfg)
