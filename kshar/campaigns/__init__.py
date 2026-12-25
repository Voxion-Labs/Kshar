# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Campaign specification loading, Monte Carlo sweeps, execution, and replay."""

from __future__ import annotations

from kshar.campaigns.loader import (
    CampaignSpec,
    canonical_json_bytes,
    compute_config_digest,
    load_campaign,
    load_schema,
    parse_campaign_mapping,
    resolve_schemas_dir,
    validate_report_payload,
)
from kshar.campaigns.monte_carlo import (
    ConfidenceInterval,
    MonteCarloConfig,
    MonteCarloSummary,
    normal_mean_ci95,
    run_model_monte_carlo,
    run_sweep_matrix,
    run_tensor_monte_carlo,
    summarize_latencies_ns,
    wilson_score_interval,
)
from kshar.campaigns.replay import (
    ReplayBundle,
    ReplayVerificationResult,
    build_replay_bundle,
    compute_fault_fingerprint,
    export_replay_bundle,
    load_replay_bundle,
    replay_campaign,
)
from kshar.campaigns.runner import (
    CampaignExecutionResult,
    EnvironmentSnapshot,
    StressExecutionRecord,
    capture_environment,
    run_campaign,
    save_report_json,
)

__all__ = [
    "CampaignExecutionResult",
    "CampaignSpec",
    "ConfidenceInterval",
    "EnvironmentSnapshot",
    "MonteCarloConfig",
    "MonteCarloSummary",
    "ReplayBundle",
    "ReplayVerificationResult",
    "StressExecutionRecord",
    "build_replay_bundle",
    "canonical_json_bytes",
    "capture_environment",
    "compute_config_digest",
    "compute_fault_fingerprint",
    "export_replay_bundle",
    "load_campaign",
    "load_replay_bundle",
    "load_schema",
    "normal_mean_ci95",
    "parse_campaign_mapping",
    "replay_campaign",
    "resolve_schemas_dir",
    "run_campaign",
    "run_model_monte_carlo",
    "run_sweep_matrix",
    "run_tensor_monte_carlo",
    "save_report_json",
    "summarize_latencies_ns",
    "validate_report_payload",
    "wilson_score_interval",
]
