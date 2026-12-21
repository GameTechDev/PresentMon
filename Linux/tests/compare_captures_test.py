#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Portable [ci] smoke tests for scripts/compare-captures.py."""

from __future__ import annotations

import json
import pathlib
import subprocess
import sys
import tempfile
import unittest


REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]
SCRIPT = REPO_ROOT / "scripts" / "compare-captures.py"


class CompareCapturesTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp_dir = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.temp_dir.name)
        self.stem_a = self.root / "a"
        self.stem_b = self.root / "b"
        frame_csv = "Application,msBetweenPresents\napp,16.0\napp,17.0\n"
        pathlib.Path(f"{self.stem_a}_frames.csv").write_text(frame_csv, encoding="utf-8")
        pathlib.Path(f"{self.stem_b}_frames.csv").write_text(frame_csv, encoding="utf-8")
        self.recorder_log = self.root / "recorder.log"

    def tearDown(self) -> None:
        self.temp_dir.cleanup()

    def run_compare(self) -> tuple[subprocess.CompletedProcess[str], dict[str, object]]:
        result = subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                str(self.stem_a),
                str(self.stem_b),
                "--recorder-log",
                str(self.recorder_log),
                "--json",
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        return result, json.loads(result.stdout)

    def test_missing_segment_ipc_jsonl_event_fails(self) -> None:
        self.recorder_log.write_text(
            "[info] segment.ipc: this is a text log, not JSONL\n",
            encoding="utf-8",
        )

        result, report = self.run_compare()

        self.assertEqual(result.returncode, 1)
        self.assertEqual(report["verdict"], "FAIL")
        self.assertIn("missing_segment_ipc_event", report["failures"])
        self.assertIsNone(report["segment_ipc"])

    def test_last_warn_segment_ipc_event_fails(self) -> None:
        events = [
            {"event": "segment.ipc", "severity": "info", "fields": {}},
            {
                "event": "segment.ipc",
                "severity": "warn",
                "fields": {
                    "layer_reported_drops": 0,
                    "sequence_gaps": 0,
                    "peer_rejected": 0,
                    "max_queued_bytes": 0,
                },
            },
        ]
        self.recorder_log.write_text(
            "".join(json.dumps(event) + "\n" for event in events),
            encoding="utf-8",
        )

        result, report = self.run_compare()

        self.assertEqual(result.returncode, 1)
        self.assertEqual(report["verdict"], "FAIL")
        self.assertIn("segment_ipc_warn", report["failures"])

    def test_last_info_segment_ipc_event_passes(self) -> None:
        events = [
            {"event": "segment.ipc", "severity": "warn", "fields": {}},
            {
                "event": "segment.ipc",
                "severity": "info",
                "fields": {
                    "layer_reported_drops": 99,
                    "sequence_gaps": 88,
                    "peer_rejected": 77,
                    "max_queued_bytes": 65536,
                },
            },
        ]
        self.recorder_log.write_text(
            "".join(json.dumps(event) + "\n" for event in events),
            encoding="utf-8",
        )

        result, report = self.run_compare()

        self.assertEqual(result.returncode, 0)
        self.assertEqual(report["verdict"], "PASS")
        self.assertEqual(report["segment_ipc"]["severity"], "info")


if __name__ == "__main__":
    unittest.main()
