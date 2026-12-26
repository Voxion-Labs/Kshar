# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Schema-validated TOML/JSON loader and canonical digest builder for Kshar campaigns."""

from __future__ import annotations

import hashlib
import importlib
import json
import tomllib
from collections.abc import Mapping
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from kshar.config import DEFAULT_SEED
from kshar.exceptions import KsharValidationError

_SCHEMAS_DIR = Path(__file__).resolve().parent.parent.parent / "schemas"


def resolve_schemas_dir(schemas_dir: Path | None = None) -> Path:
    """Resolve the repository ``schemas`` directory path."""
    target = schemas_dir if schemas_dir is not None else _SCHEMAS_DIR
    if not target.is_dir():
        raise KsharValidationError(f"Schemas directory not found: {target}")
    return target


def load_schema(schema_name: str, schemas_dir: Path | None = None) -> dict[str, Any]:
    """Load a JSON Schema file by filename from ``schemas/``."""
    base = resolve_schemas_dir(schemas_dir)
    schema_path = base / schema_name
    if not schema_path.is_file():
        raise KsharValidationError(f"JSON Schema file not found: {schema_path}")
    try:
        parsed = json.loads(schema_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise KsharValidationError(f"Failed to parse JSON Schema '{schema_path}': {exc}") from exc
    if not isinstance(parsed, dict):
        raise KsharValidationError(f"Schema '{schema_path}' top-level value must be an object")
    return dict(parsed)


def validate_against_schema(payload: Mapping[str, Any], schema: dict[str, Any]) -> None:
    """Validate ``payload`` against a Draft 2020-12 JSON Schema when ``jsonschema`` exists."""
    try:
        js_mod = importlib.import_module("jsonschema")
    except ImportError:
        return
    validator_cls = js_mod.Draft202012Validator
    validator = validator_cls(schema)
    errors = sorted(validator.iter_errors(dict(payload)), key=lambda err: list(err.absolute_path))
    if errors:
        first = errors[0]
        loc = ".".join(str(p) for p in first.absolute_path) or "<root>"
        raise KsharValidationError(f"Schema validation error at '{loc}': {first.message}")


def _validate_with_jsonschema(payload: Mapping[str, Any], schema: dict[str, Any]) -> None:
    validate_against_schema(payload, schema)


def validate_report_payload(
    payload: Mapping[str, Any],
    *,
    schemas_dir: Path | None = None,
) -> None:
    """Validate an exported report dictionary against ``report_v1.schema.json``."""
    schema = load_schema("report_v1.schema.json", schemas_dir=schemas_dir)
    _validate_with_jsonschema(payload, schema)


def canonical_json_bytes(payload: Mapping[str, Any]) -> bytes:
    """Serialize mapping deterministically using sorted keys and compact separators."""
    return json.dumps(payload, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode(
        "utf-8"
    )


def compute_config_digest(payload: Mapping[str, Any]) -> str:
    """Compute SHA-256 hex digest over canonical JSON serialization of ``payload``."""
    return hashlib.sha256(canonical_json_bytes(payload)).hexdigest()


@dataclass(frozen=True, slots=True)
class CampaignSpec:
    """Validated immutable representation of a Kshar experiment campaign."""

    schema_version: int
    campaign_id: str
    name: str
    mode: str
    description: str
    tags: tuple[str, ...]
    seed: int
    run_id: int
    strict_determinism: bool
    pin_threads: bool
    wall_timeout_ms: int
    max_rss_bytes: int
    max_temp_celsius: float
    abort_on_nan_cascade: bool
    fault: dict[str, Any] | None
    stress: dict[str, Any] | None
    ml: dict[str, Any] | None
    sweep: dict[str, Any] | None
    telemetry: dict[str, Any] | None
    raw: dict[str, Any]
    config_digest_sha256: str
    source_path: Path | None = None


def _require_mapping(value: Any, field_name: str) -> dict[str, Any]:
    if not isinstance(value, Mapping):
        raise KsharValidationError(f"Campaign field '{field_name}' must be an object/table")
    return dict(value)


def parse_campaign_mapping(
    raw_payload: Mapping[str, Any],
    *,
    schemas_dir: Path | None = None,
    source_path: Path | None = None,
) -> CampaignSpec:
    """Validate and construct a ``CampaignSpec`` from an in-memory mapping."""
    payload = dict(raw_payload)
    schema = load_schema("campaign_v1.schema.json", schemas_dir=schemas_dir)
    _validate_with_jsonschema(payload, schema)

    schema_ver = payload.get("schema_version")
    if schema_ver != 1:
        raise KsharValidationError(f"Unsupported campaign schema_version: {schema_ver!r}")

    camp = _require_mapping(payload.get("campaign"), "campaign")
    camp_id = str(camp.get("id", "")).strip()
    camp_name = str(camp.get("name", "")).strip()
    mode = str(camp.get("mode", "")).strip()
    if not camp_id or not camp_name or not mode:
        raise KsharValidationError("campaign.id, campaign.name, and campaign.mode are required")

    repro = _require_mapping(payload.get("reproducibility", {}), "reproducibility")
    seed = int(repro.get("campaign_seed", DEFAULT_SEED))
    run_id = int(repro.get("run_id", 0))
    strict_det = bool(repro.get("strict_determinism", True))
    pin_threads = bool(repro.get("pin_threads", False))

    watch = _require_mapping(payload.get("watchdogs", {}), "watchdogs")
    wall_timeout_ms = int(watch.get("wall_timeout_ms", 30_000))
    max_rss_bytes = int(watch.get("max_rss_bytes", 4 * 1024 * 1024 * 1024))
    max_temp_celsius = float(watch.get("max_temp_celsius", 95.0))
    abort_on_nan = bool(watch.get("abort_on_nan_cascade", False))

    fault = _require_mapping(payload["fault"], "fault") if "fault" in payload else None
    stress = _require_mapping(payload["stress"], "stress") if "stress" in payload else None
    ml = _require_mapping(payload["ml"], "ml") if "ml" in payload else None
    sweep = _require_mapping(payload["sweep"], "sweep") if "sweep" in payload else None
    telemetry = (
        _require_mapping(payload["telemetry"], "telemetry") if "telemetry" in payload else None
    )

    if mode == "fault" and fault is None:
        raise KsharValidationError("Campaign with mode='fault' requires a [fault] section")
    if mode == "stress" and stress is None:
        raise KsharValidationError("Campaign with mode='stress' requires a [stress] section")

    raw_tags = camp.get("tags", [])
    tags = tuple(str(t) for t in raw_tags) if isinstance(raw_tags, list) else ()
    digest = compute_config_digest(payload)

    return CampaignSpec(
        schema_version=1,
        campaign_id=camp_id,
        name=camp_name,
        mode=mode,
        description=str(camp.get("description", "")),
        tags=tags,
        seed=seed,
        run_id=run_id,
        strict_determinism=strict_det,
        pin_threads=pin_threads,
        wall_timeout_ms=wall_timeout_ms,
        max_rss_bytes=max_rss_bytes,
        max_temp_celsius=max_temp_celsius,
        abort_on_nan_cascade=abort_on_nan,
        fault=fault,
        stress=stress,
        ml=ml,
        sweep=sweep,
        telemetry=telemetry,
        raw=payload,
        config_digest_sha256=digest,
        source_path=source_path,
    )


def load_campaign(
    path: str | Path,
    *,
    schemas_dir: Path | None = None,
) -> CampaignSpec:
    """Load and validate a TOML or JSON campaign configuration from disk."""
    cfg_path = Path(path)
    if not cfg_path.is_file():
        raise KsharValidationError(f"Campaign file not found: {cfg_path}")

    suffix = cfg_path.suffix.lower()
    parsed: Any = None
    try:
        if suffix == ".toml":
            with cfg_path.open("rb") as fh:
                parsed = tomllib.load(fh)
        elif suffix == ".json":
            parsed = json.loads(cfg_path.read_text(encoding="utf-8"))
        else:
            raise KsharValidationError(
                f"Unsupported campaign file extension '{suffix}'; expected .toml or .json"
            )
    except (OSError, tomllib.TOMLDecodeError, json.JSONDecodeError) as exc:
        raise KsharValidationError(f"Failed to parse campaign file '{cfg_path}': {exc}") from exc

    if not isinstance(parsed, Mapping):
        raise KsharValidationError(f"Campaign file '{cfg_path}' root must be an object/table")
    return parse_campaign_mapping(parsed, schemas_dir=schemas_dir, source_path=cfg_path)
