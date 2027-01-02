# ADR 0002: Zero-JS Pure-Python TUI & Static HTML5/CSS/SVG Frontend

- **Status:** Accepted
- **Date:** 2026-12-30
- **Owners:** Voxion Labs (`@R-Jena`, `rudrajena.ventures@outlook.com`)
- **Affected Paths:** `kshar/frontend/`, `kshar/api/server.py`, `scripts/check_all.py`,
  `.github/voxion-bot/policy.json`

---

## Context

Kshar generates visual telemetry outputs—HDR latency percentile histograms, empirical Roofline
ceilings, per-layer ML fault-sensitivity bar charts, drift heatmaps, and baseline-vs.-candidate
regression diffs—that must remain inspectable both inside headless CI/SSH terminal sessions and
as standalone archived files shared for offline audit or PR review.

Web-UI frameworks built on Node.js, JavaScript, or TypeScript introduce transitive dependency
trees, build-pipeline lockfiles, client-side script execution surfaces, and brittle external
CDN asset assumptions that degrade offline portability and complicate security auditing.

---

## Decision

1. Implement **all** user-facing diagnostic and reporting interfaces strictly in typed Python
   (`mypy --strict`) with zero client-side JavaScript:
   - **Terminal UI (`kshar/frontend/tui/`):** Pure-Python ANSI/Unicode box-drawing dashboard
     and section inspector (`widgets.py`, `dashboard.py`, `inspector.py`) with automatic
     `ascii_only` fallback.
   - **Static Web Report Builder (`kshar/frontend/report_web/`):** Self-contained HTML5 + CSS +
     inline vector `<svg>` compiler (`svg_charts.py`, `builder.py`, `templates/{base.html,
     report.html,styles.css}`) using a dark neutral studio palette (`#131314`, `#1b1b1e`) and
     embedding `kshar_logo.jpg` directly as a base64 `data:image/jpeg` URI.
2. Pair static reports with a dependency-free loopback HTTP JSON/SSE server
   (`kshar/api/server.py`) bound exclusively to `127.0.0.1` by default.
3. Enforce a hard **Zero-JS / Zero-TS / Zero-Node** invariant in CI:
   - `.github/voxion-bot/policy.json` and `scripts/check_all.py` reject tracked `.js`, `.jsx`,
     `.ts`, `.tsx`, `.mjs`, `.cjs`, `package.json`, and `node_modules`.
   - `build_static_report_html()` raises `KsharValidationError` if `<script` appears anywhere
     in rendered HTML, and all dynamic fields pass through `html.escape(..., quote=True)`.

---

## Alternatives Considered

- **Single-Page Web App (React / TypeScript / Vite):**
  - *Rejected:* Adds Node.js tooling, `node_modules` supply-chain surface, violates Zero-JS policy,
    and requires an HTTP server or bundled script runtime to view exported telemetry reports.
- **Third-Party Python Charting Libraries (`matplotlib`, `plotly`, `bokeh`):**
  - *Rejected:* Heavy transitive native/runtime footprint or embedded `<script>` bundles inside
    HTML exports.

---

## Consequences

### Positive
- Exported `.html` reports open cleanly in any local browser offline with embedded SVG vector
  charts, zero external network requests, zero XSS script execution risk, and light-mode
  `@media print` support.
- Zero frontend package manager, bundler, or Node runtime required in CI or user environments.
- Every template and SVG renderer executes deterministically under `pytest`
  (`tests/python/test_svg_reports.py`).

### Trade-offs
- Interactive state changes (filtering/re-sorting views dynamically) occur through CLI/TUI flags
  or JSON API endpoints rather than in-browser client DOM scripting.
