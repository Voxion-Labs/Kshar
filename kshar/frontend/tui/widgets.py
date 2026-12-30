# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Pure-Python terminal UI layout primitives, tables, sparklines, and progress bars."""

from __future__ import annotations

import math
import re
from collections.abc import Sequence

_ANSI_ESCAPE_RE = re.compile(r"\x1b\[[0-9;]*m")

_SPARK_UNICODE = "\u2581\u2582\u2583\u2584\u2585\u2586\u2587\u2588"
_SPARK_ASCII = " .:-=+*#%@"

ANSI_RESET = "\x1b[0m"
ANSI_BOLD = "\x1b[1m"
ANSI_DIM = "\x1b[2m"
ANSI_RED = "\x1b[31m"
ANSI_GREEN = "\x1b[32m"
ANSI_YELLOW = "\x1b[33m"
ANSI_CYAN = "\x1b[36m"


def visible_length(text: str) -> int:
    """Return display length of text ignoring ANSI SGR escape sequences."""
    return len(_ANSI_ESCAPE_RE.sub("", text))


def style_text(text: str, ansi_code: str, *, color: bool = False) -> str:
    """Wrap text in ANSI color/style codes when ``color=True``."""
    if not color or not ansi_code or not text:
        return text
    return f"{ansi_code}{text}{ANSI_RESET}"


def truncate_text(text: str, max_width: int, *, ellipsis: str = "...") -> str:
    """Clamp plain text safely to ``max_width`` characters."""
    if max_width <= 0:
        return ""
    clean = _ANSI_ESCAPE_RE.sub("", text).replace("\r", " ").replace("\n", " ")
    if len(clean) <= max_width:
        return clean
    if max_width <= len(ellipsis):
        return clean[:max_width]
    return clean[: max_width - len(ellipsis)] + ellipsis


def pad_cell(text: str, width: int, *, align_right: bool = False) -> str:
    """Pad or truncate ``text`` to exact display ``width``."""
    if width <= 0:
        return ""
    vis = visible_length(text)
    if vis > width:
        plain = truncate_text(text, width)
        vis = len(plain)
        text = plain
    pad = max(0, width - vis)
    if align_right:
        return (" " * pad) + text
    return text + (" " * pad)


def render_progress_bar(
    ratio: float,
    *,
    width: int = 24,
    ascii_only: bool = False,
    color: bool = False,
    label: str = "",
) -> str:
    """Render a bounded horizontal meter bar with percentage suffix."""
    clamped = 0.0 if not math.isfinite(ratio) else max(0.0, min(1.0, float(ratio)))
    bar_width = max(4, width)
    filled = round(clamped * bar_width)
    fill_char = "#" if ascii_only else "\u2588"
    empty_char = "-" if ascii_only else "\u2591"
    inner = (fill_char * filled) + (empty_char * (bar_width - filled))
    if color:
        tone = ANSI_GREEN if clamped < 0.5 else (ANSI_YELLOW if clamped < 0.85 else ANSI_RED)
        inner = style_text(inner, tone, color=True)
    pct = f"{clamped * 100.0:5.1f}%"
    suffix = f" {label}" if label else ""
    return f"[{inner}] {pct}{suffix}"


def render_sparkline(values: Sequence[float], *, width: int = 32, ascii_only: bool = False) -> str:
    """Render a compact single-line sparkline over numeric series values."""
    finite = [float(v) for v in values if math.isfinite(float(v))]
    if not finite:
        return "(no data)"
    sampled = _downsample_series(finite, max(1, width))
    lo = min(sampled)
    hi = max(sampled)
    glyphs = _SPARK_ASCII if ascii_only else _SPARK_UNICODE
    span = hi - lo
    if span <= 0.0:
        mid_idx = len(glyphs) // 2
        return glyphs[mid_idx] * len(sampled)
    chars: list[str] = []
    max_idx = len(glyphs) - 1
    for val in sampled:
        norm = (val - lo) / span
        idx = max(0, min(max_idx, round(norm * max_idx)))
        chars.append(glyphs[idx])
    return "".join(chars)


def _downsample_series(values: list[float], target_len: int) -> list[float]:
    if len(values) <= target_len:
        return values
    step = len(values) / float(target_len)
    out: list[float] = []
    for idx in range(target_len):
        start = int(idx * step)
        end = max(start + 1, int((idx + 1) * step))
        bucket = values[start:end]
        out.append(sum(bucket) / float(len(bucket)))
    return out


def render_key_value_table(
    rows: Sequence[tuple[str, str]],
    *,
    width: int = 92,
    key_width: int = 24,
) -> list[str]:
    """Format aligned ``Key : Value`` lines fitting inside ``width``."""
    safe_width = max(20, width)
    kw = max(8, min(key_width, safe_width - 8))
    vw = max(4, safe_width - kw - 3)
    out: list[str] = []
    for key, val in rows:
        k_cell = pad_cell(key, kw)
        v_cell = truncate_text(val, vw)
        out.append(f"{k_cell} : {v_cell}")
    return out


def render_data_table(
    headers: Sequence[str],
    rows: Sequence[Sequence[str]],
    *,
    max_width: int = 92,
    align_right: Sequence[bool] | None = None,
    ascii_only: bool = False,
) -> list[str]:
    """Render an aligned multi-column table clamped within ``max_width``."""
    if not headers:
        return []
    cols = len(headers)
    norm_rows = [list(r[:cols]) + [""] * max(0, cols - len(r)) for r in rows]
    widths = [visible_length(h) for h in headers]
    for row in norm_rows:
        for idx, cell in enumerate(row):
            widths[idx] = max(widths[idx], visible_length(cell))

    sep_overhead = 3 * max(0, cols - 1)
    budget = max(cols * 4, max_width - sep_overhead)
    total = sum(widths)
    if total > budget:
        widths = _shrink_column_widths(widths, budget)

    flags = list(align_right) if align_right is not None else [False] * cols
    if len(flags) < cols:
        flags.extend([False] * (cols - len(flags)))

    header_line = " | ".join(pad_cell(headers[i], widths[i]) for i in range(cols))
    rule_char = "-" if ascii_only else "\u2500"
    rule_sep = "-+-" if ascii_only else "\u2500\u253c\u2500"
    rule_line = rule_sep.join(rule_char * widths[i] for i in range(cols))
    lines = [header_line, rule_line]
    for row in norm_rows:
        cells = [pad_cell(row[i], widths[i], align_right=flags[i]) for i in range(cols)]
        lines.append(" | ".join(cells))
    return lines


def _shrink_column_widths(widths: list[int], budget: int) -> list[int]:
    adjusted = list(widths)
    min_col = 4
    while sum(adjusted) > budget:
        max_val = max(adjusted)
        if max_val <= min_col:
            break
        widest_idx = adjusted.index(max_val)
        adjusted[widest_idx] -= 1
    return adjusted


def render_box(
    title: str,
    lines: Sequence[str],
    *,
    width: int = 96,
    color: bool = False,
    ascii_only: bool = False,
) -> str:
    """Wrap body lines in a titled Unicode or ASCII border box."""
    box_w = max(24, width)
    inner_w = box_w - 4
    tl, tr, bl, br = (
        ("+", "+", "+", "+")
        if ascii_only
        else ("\u250c", "\u2510", "\u2514", "\u2518")
    )
    horiz = "-" if ascii_only else "\u2500"
    vert = "|" if ascii_only else "\u2502"

    title_clean = truncate_text(title.strip(), max(4, box_w - 8))
    if title_clean:
        title_label = f" {title_clean} "
        styled_title = style_text(title_label, ANSI_BOLD + ANSI_CYAN, color=color)
        fill_len = max(1, box_w - 3 - len(title_label))
        top_border = f"{tl}{horiz}{styled_title}{horiz * fill_len}{tr}"
    else:
        top_border = f"{tl}{horiz * (box_w - 2)}{tr}"

    bottom_border = f"{bl}{horiz * (box_w - 2)}{br}"
    body: list[str] = [top_border]
    content_lines = list(lines) if lines else ["(empty)"]
    for raw_line in content_lines:
        for sub in raw_line.splitlines() or [""]:
            padded = pad_cell(sub, inner_w)
            body.append(f"{vert} {padded} {vert}")
    body.append(bottom_border)
    return "\n".join(body)
