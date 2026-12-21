#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Compare two PresentMon-Linux capture outname stems for parity verdicts.

Usage:
  scripts/compare-captures.py A B --recorder-log PATH [--json] [--allow-drops]
  A and B are --outname stems (without _frames.csv / _summary.txt suffixes).

The severity of the last segment.ipc event in B's JSONL recorder log supplies IPC health. A warn event fails the
comparison (unless --allow-drops is used), and a recorder log without a segment.ipc JSONL event fails.

Exit 0 when the verdict is PASS, 1 when FAIL, 2 when an input is missing.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import pathlib
import statistics
import sys
from typing import Any


FRAME_COUNT_RATIO_MIN = 0.85
FRAME_COUNT_RATIO_MAX = 1.15
MEDIAN_DELTA_MS_MAX = 1.5
P99_DELTA_MS_MAX = 4.0
EMPTY_COLUMN_DELTA_MAX = 0.05


def _read_summary(stem: pathlib.Path) -> dict[str, str]:
    path = pathlib.Path(f"{stem}_summary.txt")
    if not path.is_file():
        return {}
    out: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        text = line.strip()
        if not text or ":" not in text:
            continue
        key, _, value = text.partition(":")
        out[key.strip()] = value.strip()
    return out


def _read_frames(stem: pathlib.Path) -> tuple[list[str], list[dict[str, str]]]:
    path = pathlib.Path(f"{stem}_frames.csv")
    if not path.is_file():
        return [], []
    with path.open(newline="", encoding="utf-8", errors="replace") as handle:
        reader = csv.DictReader(handle)
        rows = list(reader)
        return list(reader.fieldnames or []), rows


def _read_segment_ipc(path: pathlib.Path) -> dict[str, Any] | None:
    """Last complete segment.ipc event from a JSONL recorder log."""
    last: dict[str, Any] | None = None
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return None
    for line in lines:
        try:
            event = json.loads(line)
        except json.JSONDecodeError:
            continue
        if (
            isinstance(event, dict)
            and event.get("event") == "segment.ipc"
            and isinstance(event.get("fields"), dict)
        ):
            last = event
    return last


def _segment_ipc_summary(event: dict[str, Any] | None) -> dict[str, Any] | None:
    """Severity and selected diagnostic fields from a segment.ipc event."""
    if event is None:
        return None
    fields = event["fields"]
    return {
        "severity": event.get("severity"),
        "layer_reported_drops": fields.get("layer_reported_drops"),
        "sequence_gaps": fields.get("sequence_gaps"),
        "peer_rejected": fields.get("peer_rejected"),
        "presents_ingested": fields.get("presents_ingested"),
        "max_queued": fields.get("max_queued_bytes"),
        "rejected_build": fields.get("rejected_build"),
        "protocol_errors": fields.get("protocol_errors"),
    }


def _json_safe(value: Any) -> Any:
    """Recursively replaces NaN/Inf (not representable in JSON) with None."""
    if isinstance(value, float) and not math.isfinite(value):
        return None
    if isinstance(value, dict):
        return {key: _json_safe(item) for key, item in value.items()}
    if isinstance(value, (list, tuple)):
        return [_json_safe(item) for item in value]
    return value


def _to_float(value: str | None) -> float | None:
    if value is None:
        return None
    text = value.strip()
    if not text:
        return None
    try:
        return float(text)
    except ValueError:
        return None


def _percentile(sorted_values: list[float], pct: float) -> float:
    if not sorted_values:
        return math.nan
    if len(sorted_values) == 1:
        return sorted_values[0]
    rank = (len(sorted_values) - 1) * pct
    low = math.floor(rank)
    high = math.ceil(rank)
    if low == high:
        return sorted_values[low]
    weight = rank - low
    return sorted_values[low] * (1.0 - weight) + sorted_values[high] * weight


def _ms_between_presents(rows: list[dict[str, str]]) -> list[float]:
    values: list[float] = []
    for row in rows:
        value = _to_float(row.get("msBetweenPresents"))
        if value is not None and value >= 0.0:
            values.append(value)
    return values


def _column_emptiness(fieldnames: list[str], rows: list[dict[str, str]]) -> dict[str, float]:
    if not rows:
        return {name: 1.0 for name in fieldnames}
    out: dict[str, float] = {}
    for name in fieldnames:
        empty = 0
        for row in rows:
            value = row.get(name)
            if value is None or not value.strip():
                empty += 1
        out[name] = empty / float(len(rows))
    return out


def compare(
    stem_a: pathlib.Path,
    stem_b: pathlib.Path,
    recorder_log: pathlib.Path,
    allow_drops: bool = False,
) -> dict[str, Any]:
    fields_a, rows_a = _read_frames(stem_a)
    fields_b, rows_b = _read_frames(stem_b)
    summary_a = _read_summary(stem_a)
    summary_b = _read_summary(stem_b)

    count_a = len(rows_a)
    count_b = len(rows_b)
    if count_a == 0 or count_b == 0:
        ratio = math.nan
    else:
        ratio = count_b / float(count_a)

    ms_a = sorted(_ms_between_presents(rows_a))
    ms_b = sorted(_ms_between_presents(rows_b))
    median_a = statistics.median(ms_a) if ms_a else math.nan
    median_b = statistics.median(ms_b) if ms_b else math.nan
    p99_a = _percentile(ms_a, 0.99)
    p99_b = _percentile(ms_b, 0.99)

    emptiness_a = _column_emptiness(fields_a, rows_a)
    emptiness_b = _column_emptiness(fields_b, rows_b)
    shared_columns = sorted(set(emptiness_a) & set(emptiness_b))
    emptiness_deltas = {
        name: abs(emptiness_a[name] - emptiness_b[name]) for name in shared_columns
    }
    max_empty_delta = max(emptiness_deltas.values()) if emptiness_deltas else 0.0

    summary_keys = sorted(set(summary_a) | set(summary_b))
    summary_diff = {
        key: {"a": summary_a.get(key), "b": summary_b.get(key)}
        for key in summary_keys
        if summary_a.get(key) != summary_b.get(key)
    }

    failures: list[str] = []
    if count_a == 0 or count_b == 0:
        failures.append("missing_frames")
    else:
        if ratio < FRAME_COUNT_RATIO_MIN or ratio > FRAME_COUNT_RATIO_MAX:
            failures.append("frame_count_ratio")
        if math.isnan(median_a) or math.isnan(median_b):
            failures.append("missing_msBetweenPresents")
        elif abs(median_b - median_a) > MEDIAN_DELTA_MS_MAX:
            failures.append("median_msBetweenPresents")
        if math.isnan(p99_a) or math.isnan(p99_b):
            failures.append("missing_p99_msBetweenPresents")
        elif abs(p99_b - p99_a) > P99_DELTA_MS_MAX:
            failures.append("p99_msBetweenPresents")
        if max_empty_delta > EMPTY_COLUMN_DELTA_MAX:
            failures.append("column_emptiness")

    segment_ipc = _segment_ipc_summary(_read_segment_ipc(recorder_log))
    notes: list[str] = []
    if segment_ipc is None:
        failures.append("missing_segment_ipc_event")
    elif segment_ipc["severity"] == "warn":
        (notes if allow_drops else failures).append("segment_ipc_warn")

    verdict = "PASS" if not failures else "FAIL"
    return {
        "verdict": verdict,
        "failures": failures,
        "notes": notes,
        "a": str(stem_a),
        "b": str(stem_b),
        "frame_count": {"a": count_a, "b": count_b, "ratio": ratio},
        "msBetweenPresents": {
            "median": {"a": median_a, "b": median_b, "delta": median_b - median_a},
            "p99": {"a": p99_a, "b": p99_b, "delta": p99_b - p99_a},
            "sample_count": {"a": len(ms_a), "b": len(ms_b)},
        },
        "column_emptiness": {
            "max_delta": max_empty_delta,
            "deltas": emptiness_deltas,
        },
        "summary_diff": summary_diff,
        "segment_ipc": segment_ipc,
        "thresholds": {
            "frame_count_ratio": [FRAME_COUNT_RATIO_MIN, FRAME_COUNT_RATIO_MAX],
            "median_delta_ms_max": MEDIAN_DELTA_MS_MAX,
            "p99_delta_ms_max": P99_DELTA_MS_MAX,
            "empty_column_delta_max": EMPTY_COLUMN_DELTA_MAX,
        },
    }


def _print_text(report: dict[str, Any]) -> None:
    print(f"verdict: {report['verdict']}")
    print(
        "frames: "
        f"{report['frame_count']['a']} -> {report['frame_count']['b']} "
        f"(ratio={report['frame_count']['ratio']})"
    )
    ms = report["msBetweenPresents"]
    print(
        "msBetweenPresents median: "
        f"{ms['median']['a']} -> {ms['median']['b']} "
        f"(delta={ms['median']['delta']})"
    )
    print(
        "msBetweenPresents p99: "
        f"{ms['p99']['a']} -> {ms['p99']['b']} "
        f"(delta={ms['p99']['delta']})"
    )
    print(f"column emptiness max_delta: {report['column_emptiness']['max_delta']}")
    if report["summary_diff"]:
        print("summary_diff:")
        for key, pair in report["summary_diff"].items():
            print(f"  {key}: {pair['a']} -> {pair['b']}")
    segment_ipc = report["segment_ipc"]
    if segment_ipc is not None:
        print(
            "segment.ipc b: "
            f"severity={segment_ipc['severity']} "
            f"drops={segment_ipc['layer_reported_drops']} gaps={segment_ipc['sequence_gaps']} "
            f"peer_rejected={segment_ipc['peer_rejected']} ingested={segment_ipc['presents_ingested']} "
            f"max_queued={segment_ipc['max_queued']} bytes"
        )
    if report["failures"]:
        print("failures: " + ", ".join(report["failures"]))
    if report["notes"]:
        print("notes: " + ", ".join(report["notes"]))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("a", help="Baseline --outname stem")
    parser.add_argument("b", help="Candidate --outname stem")
    parser.add_argument("--recorder-log", required=True, type=pathlib.Path, help="Candidate B JSONL recorder log")
    parser.add_argument("--json", action="store_true", help="Emit JSON report")
    parser.add_argument(
        "--allow-drops",
        action="store_true",
        help="Do not fail when B's final segment.ipc event has warn severity",
    )
    args = parser.parse_args()

    missing = [
        stem for stem in (args.a, args.b) if not pathlib.Path(f"{stem}_frames.csv").is_file()
    ]
    if missing:
        for stem in missing:
            print(f"error: {stem}_frames.csv not found", file=sys.stderr)
        return 2
    if not args.recorder_log.is_file():
        print(f"error: recorder log {args.recorder_log} not found", file=sys.stderr)
        return 2

    report = compare(
        pathlib.Path(args.a),
        pathlib.Path(args.b),
        args.recorder_log,
        allow_drops=args.allow_drops,
    )
    if args.json:
        print(json.dumps(_json_safe(report), indent=2, allow_nan=False, default=str))
    else:
        _print_text(report)
    return 0 if report["verdict"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
