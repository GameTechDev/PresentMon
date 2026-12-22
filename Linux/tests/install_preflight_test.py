#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Tests for the glibc preflight in scripts/package/install.sh.

Each test copies install.sh into a temporary package directory, writes the MIN_GLIBC baseline (or a damaged variant),
puts stub getconf and sudo commands first on PATH, and sets HOME to a temporary directory. The stub sudo records and
refuses every call, so no test can change the real system; only --portable runs are expected to reach the end of the
script. Refusals must change nothing in the package directory and must not call sudo.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
import unittest

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
INSTALL_SH = os.path.normpath(os.path.join(TESTS_DIR, "..", "scripts", "package", "install.sh"))

MALFORMED = "install: MIN_GLIBC records a malformed glibc version"
UNREADABLE = "install: MIN_GLIBC cannot be read; refusing to install (damaged package)"
MISSING_WARNING = "install: WARNING: no MIN_GLIBC in this package; skipping the glibc check"


def _listing(root: str) -> list[str]:
    """Sorted relative paths under root (directories and files), used to prove nothing was written."""
    entries: list[str] = []
    for dirpath, dirnames, filenames in os.walk(root):
        for name in dirnames + filenames:
            entries.append(os.path.relpath(os.path.join(dirpath, name), root))
    return sorted(entries)


class InstallPreflightTest(unittest.TestCase):
    """Runs install.sh in a sandboxed package directory with stubbed getconf and sudo."""

    def setUp(self) -> None:
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="pmon-install-preflight-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.pkg = os.path.join(self.tmp, "presentmon-0.5.0")
        self.bin = os.path.join(self.tmp, "bin")
        self.home = os.path.join(self.tmp, "home")
        self.sudo_log = os.path.join(self.tmp, "sudo-calls.log")
        for path in (self.pkg, self.bin, self.home):
            os.makedirs(path)
        shutil.copy(INSTALL_SH, os.path.join(self.pkg, "install.sh"))
        os.chmod(os.path.join(self.pkg, "install.sh"), 0o755)
        self.write_stub("sudo", f"#!/bin/sh\necho \"$@\" >> '{self.sudo_log}'\nexit 99\n")

    def write_min_glibc(self, text: str = "2.35\n") -> None:
        """Write the package baseline file with exactly the given text (no newline is added)."""
        with open(os.path.join(self.pkg, "MIN_GLIBC"), "w", encoding="ascii", newline="") as fh:
            fh.write(text)

    def write_build_info(self, min_glibc: str = "9.99") -> None:
        """A valid BUILD_INFO.json whose minGlibc is informational: the preflight must not read it."""
        info = {"product": "presentmon", "fullVersion": "0.5.0", "minGlibc": min_glibc}
        with open(os.path.join(self.pkg, "BUILD_INFO.json"), "w", encoding="ascii") as fh:
            json.dump(info, fh)

    def write_raw_build_info(self, text: str) -> None:
        with open(os.path.join(self.pkg, "BUILD_INFO.json"), "w", encoding="ascii") as fh:
            fh.write(text)

    def write_stub(self, name: str, body: str) -> None:
        path = os.path.join(self.bin, name)
        with open(path, "w", encoding="ascii", newline="\n") as fh:
            fh.write(body)
        os.chmod(path, 0o755)

    def stub_getconf(self, output: str | None, exit_code: int = 0) -> None:
        """A getconf stub: prints output for GNU_LIBC_VERSION (or fails) and exits with exit_code."""
        printed = f"echo '{output}'" if output is not None else ":"
        self.write_stub("getconf", f"#!/bin/sh\nif [ \"$1\" = GNU_LIBC_VERSION ]; then {printed}; exit {exit_code}; fi\n"
                                   "exit 1\n")

    def run_install(self, *args: str) -> subprocess.CompletedProcess:
        env = {
            "PATH": f"{self.bin}:{os.environ.get('PATH', '/usr/bin:/bin')}",
            "HOME": self.home,
            "LANG": "C",
        }
        return subprocess.run(["/bin/bash", os.path.join(self.pkg, "install.sh"), *args], cwd=self.tmp, env=env,
                              capture_output=True, text=True, timeout=120, check=False)

    def run_portable(self) -> subprocess.CompletedProcess:
        return self.run_install("--portable", "--yes", "--no-hotkey", "--no-telemetry")

    def sudo_calls(self) -> list[str]:
        if not os.path.exists(self.sudo_log):
            return []
        with open(self.sudo_log, encoding="ascii") as fh:
            return fh.read().splitlines()

    def assert_refused(self, message: str, result: subprocess.CompletedProcess, before: list[str]) -> None:
        """A refusal names the problem, exits non-zero, changes no file, and never calls sudo."""
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(message, result.stderr)
        self.assertEqual(_listing(self.tmp), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_older_glibc_refused(self) -> None:
        self.write_min_glibc("2.35\n")
        self.stub_getconf("glibc 2.31")
        before = _listing(self.tmp)
        result = self.run_install("--install", "--yes")
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("this package requires glibc 2.35 or newer; this host has glibc 2.31", result.stderr)
        self.assertEqual(_listing(self.tmp), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_older_glibc_refused_in_portable_mode(self) -> None:
        self.write_min_glibc("2.35\n")
        self.stub_getconf("glibc 2.34")
        before = _listing(self.tmp)
        result = self.run_portable()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("this host has glibc 2.34", result.stderr)
        self.assertEqual(_listing(self.tmp), before)

    def test_minor_version_compared_numerically(self) -> None:
        self.write_min_glibc("2.35\n")
        self.stub_getconf("glibc 2.100")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.stub_getconf("glibc 2.9")
        result = self.run_portable()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("this host has glibc 2.9", result.stderr)

    def test_non_glibc_refused(self) -> None:
        self.write_min_glibc("2.35\n")
        self.stub_getconf(None, exit_code=1)
        before = _listing(self.tmp)
        result = self.run_install("--install", "--yes")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("a glibc-based Linux distribution is required", result.stderr)
        self.assertEqual(_listing(self.tmp), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_current_glibc_proceeds(self) -> None:
        self.write_min_glibc("2.35\n")
        self.stub_getconf("glibc 2.39")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Portable mode", result.stdout)
        self.assertNotIn("requires glibc", result.stderr)

    def test_exact_baseline_proceeds(self) -> None:
        self.write_min_glibc("2.35\n")
        self.stub_getconf("glibc 2.35")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_missing_min_glibc_warns_and_skips(self) -> None:
        self.stub_getconf("glibc 2.31")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(MISSING_WARNING, result.stderr)

    def test_missing_min_glibc_ignores_build_info(self) -> None:
        # Only a missing MIN_GLIBC skips the check; BUILD_INFO.json alone never supplies a baseline.
        self.write_build_info(min_glibc="2.35")
        self.stub_getconf("glibc 2.31")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(MISSING_WARNING, result.stderr)

    def test_directory_min_glibc_refused(self) -> None:
        os.makedirs(os.path.join(self.pkg, "MIN_GLIBC"))
        self.stub_getconf("glibc 2.39")
        before = _listing(self.tmp)
        result = self.run_portable()
        self.assert_refused(UNREADABLE, result, before)
        self.assertNotIn("skipping the glibc check", result.stderr)

    def test_dangling_min_glibc_symlink_refused(self) -> None:
        # A dangling link is damaged metadata, not an absent file: the check must not be skipped.
        os.symlink("no-such-file", os.path.join(self.pkg, "MIN_GLIBC"))
        self.stub_getconf("glibc 2.39")
        before = _listing(self.tmp)
        result = self.run_portable()
        self.assert_refused(UNREADABLE, result, before)
        self.assertNotIn("skipping the glibc check", result.stderr)

    def test_malformed_min_glibc_refused(self) -> None:
        for text in ("", "2", "2.35.1", "abc", " 2.35", "2.35\n2.35\n", "2.35\r\n"):
            with self.subTest(text=text):
                self.write_min_glibc(text)
                self.stub_getconf("glibc 2.39")
                before = _listing(self.tmp)
                result = self.run_portable()
                self.assert_refused(MALFORMED, result, before)

    def test_leading_zero_compared_as_decimal(self) -> None:
        # 2.035 is the minor version 35, not octal 29: it is met by a host on 2.35 and not by a host on 2.34.
        self.write_min_glibc("2.035\n")
        self.stub_getconf("glibc 2.35")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.stub_getconf("glibc 2.34")
        before = _listing(self.tmp)
        result = self.run_portable()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("this package requires glibc 2.035 or newer; this host has glibc 2.34", result.stderr)
        self.assertEqual(_listing(self.tmp), before)

    def test_damaged_build_info_does_not_change_verdict(self) -> None:
        self.write_min_glibc("2.35\n")
        self.write_raw_build_info('{"minGlibc": "2.35",}')
        self.stub_getconf("glibc 2.31")
        result = self.run_portable()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("this package requires glibc 2.35 or newer; this host has glibc 2.31", result.stderr)
        self.stub_getconf("glibc 2.39")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn("refusing", result.stderr)

    def test_build_info_minglibc_is_not_the_baseline(self) -> None:
        # MIN_GLIBC says 2.35; a BUILD_INFO.json that claims 9.99 is informational and must not refuse a 2.39 host.
        self.write_min_glibc("2.35\n")
        self.write_build_info(min_glibc="9.99")
        self.stub_getconf("glibc 2.39")
        result = self.run_portable()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_baseline_read_without_python(self) -> None:
        # The preflight reads MIN_GLIBC with standard tools only: a python3 that fails must not change the verdict.
        self.write_stub("python3", "#!/bin/sh\nexit 97\n")
        self.write_min_glibc("2.35\n")
        self.stub_getconf("glibc 2.31")
        result = self.run_portable()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("this package requires glibc 2.35 or newer; this host has glibc 2.31", result.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
