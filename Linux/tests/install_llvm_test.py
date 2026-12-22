# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Tests for scripts/ci/install-llvm.sh: the pinned repository key and the workflow's use of it.

Only the key verification is exercised (--check-key); the apt steps need root and the network and run in CI.
"""

from __future__ import annotations

import os
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(REPO, "scripts", "ci", "install-llvm.sh")
LLVM_KEY = os.path.join(REPO, "scripts", "ci", "keys", "apt-llvm-org.asc")
OTHER_KEY = os.path.join(REPO, "scripts", "portable", "keys", "ubuntu-archive.asc")
WORKFLOW = os.path.join(os.path.dirname(REPO), ".github", "workflows", "linux-build.yml")


def _check_key(path: str) -> subprocess.CompletedProcess:
    return subprocess.run(["bash", SCRIPT, "--check-key", path], capture_output=True, text=True, check=False)


class InstallLlvmTest(unittest.TestCase):
    def test_committed_key_matches_the_pinned_fingerprint(self) -> None:
        proc = _check_key(LLVM_KEY)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_other_key_is_rejected(self) -> None:
        proc = _check_key(OTHER_KEY)
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn("does not match the pinned", proc.stderr)

    def test_key_file_with_two_primary_keys_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            combined = os.path.join(tmp, "two.asc")
            with open(combined, "wb") as out:
                for path in (LLVM_KEY, OTHER_KEY):
                    with open(path, "rb") as src:
                        out.write(src.read() + b"\n")
            proc = _check_key(combined)
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn("exactly one primary key", proc.stderr)

    def test_bad_arguments_are_a_usage_error(self) -> None:
        for args in ([], ["abc"], ["21", "22"]):
            proc = subprocess.run(["bash", SCRIPT, *args], capture_output=True, text=True, check=False)
            self.assertEqual(proc.returncode, 2, (args, proc.stderr))

    def test_workflow_runs_no_remote_script(self) -> None:
        if not os.path.exists(WORKFLOW):
            self.skipTest("workflow file is not part of this checkout")
        with open(WORKFLOW, encoding="utf-8") as fh:
            text = fh.read()
        self.assertNotIn("apt.llvm.org/llvm.sh", text)
        self.assertNotIn("wget", text)
        self.assertEqual(text.count("scripts/ci/install-llvm.sh 21"), 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
