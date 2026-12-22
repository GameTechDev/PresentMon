#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Hermetic tests for the loader confinement parsers in scripts/portable/run-old-glibc-runtime-test.py.

No sysroot, no loader, and no network: the parsers and find_outside are pure functions over synthetic text and a
temporary fake sysroot.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import shutil
import subprocess
import tempfile
import time
import unittest
from unittest import mock

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PORTABLE_DIR = os.path.normpath(os.path.join(TESTS_DIR, "..", "scripts", "portable"))


def _load_driver():
    """The driver has a hyphenated file name, so load it by path."""
    spec = importlib.util.spec_from_file_location("run_old_glibc_runtime_test",
                                                  os.path.join(PORTABLE_DIR, "run-old-glibc-runtime-test.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


driver = _load_driver()

# Host path used by the offender tests; resolved with realpath because /lib is a merged-usr symlink on many hosts.
HOST_PNG = "/lib/x86_64-linux-gnu/libpng16.so.16"

SAMPLE_LIST = """\
\tlinux-vdso.so.1 (0x00007ffd1a5f1000)
\tlibc.so.6 => {root}/usr/lib/x86_64-linux-gnu/libc.so.6 (0x00007f0000000000)
\tlibm.so.6 => {root}/usr/lib/x86_64-linux-gnu/libm.so.6 (0x00007f0000100000)
\t{root}/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2 (0x00007f0000200000)
"""


class RuntimeConfinementTest(unittest.TestCase):
    """Parsers and offender rules, over synthetic loader output and a temporary fake sysroot."""

    def setUp(self) -> None:
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="pmon-confinement-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "sysroot")
        os.makedirs(os.path.join(self.root, "usr", "lib", "x86_64-linux-gnu"))
        self.exe = os.path.join(self.tmp, "build", "presentmon")
        os.makedirs(os.path.dirname(self.exe))
        self.layer = os.path.join(self.tmp, "build", "vklayer", "libpmon_vulkan_layer.so")
        os.makedirs(os.path.dirname(self.layer))

    def test_all_sysroot_list_output_passes(self) -> None:
        paths, missing = driver.parse_list_output(SAMPLE_LIST.format(root=self.root))
        self.assertEqual(missing, [])
        self.assertEqual(len(paths), 3)
        self.assertEqual(driver.find_outside(paths, self.root, [self.exe], []), [])

    def test_host_library_is_an_offender_in_list_parser(self) -> None:
        text = SAMPLE_LIST.format(root=self.root) + "\tlibpng16.so.16 => /lib/x86_64-linux-gnu/libpng16.so.16 (0x1)\n"
        paths, _missing = driver.parse_list_output(text)
        offenders = driver.find_outside(paths, self.root, [self.exe], [])
        self.assertEqual(offenders, [os.path.realpath(HOST_PNG)])

    def test_host_library_is_an_offender_in_trace_parser(self) -> None:
        trace = (f"     1234:\tcalling init: {self.root}/usr/lib/x86_64-linux-gnu/libc.so.6\n"
                 "     1234:\tcalling init: /lib/x86_64-linux-gnu/libpng16.so.16\n")
        paths = driver.parse_trace_output(trace, self.tmp)
        self.assertEqual(driver.find_outside(paths, self.root, [self.exe], []), [os.path.realpath(HOST_PNG)])

    def test_not_found_is_reported_as_missing(self) -> None:
        paths, missing = driver.parse_list_output("\tlibfoo.so.1 => not found\n")
        self.assertEqual(paths, [])
        self.assertEqual(missing, ["libfoo.so.1"])

    def test_vdso_and_static_lines_are_ignored(self) -> None:
        paths, missing = driver.parse_list_output(
            "\tlinux-vdso.so.1 (0x00007ffd1a5f1000)\n\tstatically linked\n")
        self.assertEqual(paths, [])
        self.assertEqual(missing, [])

    def test_trace_parser_reads_only_the_given_text(self) -> None:
        mine = f"  10:\tcalling init: {self.root}/usr/lib/x86_64-linux-gnu/libm.so.6\n"
        other = "  99:\tcalling init: /lib/x86_64-linux-gnu/libother.so\n"
        self.assertEqual(driver.parse_trace_output(mine, self.tmp),
                         [f"{self.root}/usr/lib/x86_64-linux-gnu/libm.so.6"])
        self.assertNotIn("/lib/x86_64-linux-gnu/libother.so", driver.parse_trace_output(mine, self.tmp))
        self.assertIn("/lib/x86_64-linux-gnu/libother.so", driver.parse_trace_output(other, self.tmp))

    def test_library_without_initializer_is_seen_in_the_loader_trace(self) -> None:
        # The confinement check reads only "calling init:" records, which is enough because the loader logs one for every
        # object it loads, even one with no DT_INIT, no DT_INIT_ARRAY and no constructor. Checked here with a real loader.
        compiler = shutil.which("cc")
        if compiler is None:
            self.skipTest("no C compiler available")
        work = os.path.join(self.tmp, "noinit")
        os.makedirs(work)
        with open(os.path.join(work, "noinit.c"), "w", encoding="ascii") as fh:
            fh.write("int noinit_fn(void) { return 1; }\n")
        with open(os.path.join(work, "main.c"), "w", encoding="ascii") as fh:
            fh.write('#include <dlfcn.h>\nint main(int c, char **v) { return dlopen(v[1], RTLD_NOW) != 0 ? 0 : 1; }\n')
        lib = os.path.join(work, "libnoinit.so")
        exe = os.path.join(work, "main")
        built = [
            subprocess.run([compiler, "-shared", "-fPIC", "-nostartfiles", os.path.join(work, "noinit.c"), "-o", lib],
                           capture_output=True, text=True, check=False),
            subprocess.run([compiler, os.path.join(work, "main.c"), "-o", exe, "-ldl"],
                           capture_output=True, text=True, check=False),
        ]
        for proc in built:
            if proc.returncode != 0:
                self.skipTest("cannot build the fixture: " + proc.stderr.strip())
        env = dict(os.environ, LD_DEBUG="files", LD_DEBUG_OUTPUT=os.path.join(work, "ld"))
        run = subprocess.run([exe, lib], env=env, capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 0, run.stderr)
        traces = [os.path.join(work, name) for name in os.listdir(work) if name.startswith("ld.")]
        self.assertEqual(len(traces), 1, traces)
        with open(traces[0], encoding="utf-8", errors="replace") as fh:
            paths = driver.parse_trace_output(fh.read(), work)
        self.assertIn(lib, paths)
        # The host's own libc is not in the fake sysroot, so judge only the fixture object.
        self.assertEqual(driver.find_outside([lib], self.root, [exe], [work]), [])
        self.assertEqual(driver.find_outside([lib], self.root, [exe], []), [lib])

    def test_relative_trace_path_resolves_against_cwd(self) -> None:
        paths = driver.parse_trace_output("  3:\tcalling init: lib/plugin.so\n", self.tmp)
        self.assertEqual(paths, [os.path.join(self.tmp, "lib/plugin.so")])
        self.assertEqual(driver.find_outside(paths, self.root, [self.exe], []),
                         [os.path.join(self.tmp, "lib/plugin.so")])

    def test_allowed_file_is_accepted(self) -> None:
        self.assertEqual(driver.find_outside([self.layer], self.root, [self.layer], []), [])
        self.assertEqual(driver.find_outside([self.layer], self.root, [self.exe], []), [self.layer])

    def test_allowed_prefix_is_accepted(self) -> None:
        build = os.path.dirname(self.layer)
        inside_build = os.path.join(build, "libhelper.so")
        self.assertEqual(driver.find_outside([inside_build], self.root, [self.exe], [build]), [])
        self.assertEqual(driver.find_outside([inside_build], self.root, [self.exe], []), [inside_build])

    def test_symlink_escaping_the_sysroot_is_an_offender(self) -> None:
        outside = os.path.join(self.tmp, "host-lib.so.6")
        with open(outside, "w", encoding="ascii") as fh:
            fh.write("host\n")
        link = os.path.join(self.root, "usr", "lib", "x86_64-linux-gnu", "libc.so.6")
        os.symlink(outside, link)
        offenders = driver.find_outside([link], self.root, [self.exe], [])
        self.assertEqual(offenders, [os.path.realpath(outside)])

    def test_symlink_inside_the_sysroot_is_accepted(self) -> None:
        target = os.path.join(self.root, "usr", "lib", "x86_64-linux-gnu", "libc.so.6")
        with open(target, "w", encoding="ascii") as fh:
            fh.write("libc\n")
        link = os.path.join(self.root, "usr", "lib", "x86_64-linux-gnu", "libc-alias.so.6")
        os.symlink("libc.so.6", link)
        self.assertEqual(driver.find_outside([link], self.root, [self.exe], []), [])

    def test_sysroot_directory_itself_is_inside(self) -> None:
        self.assertEqual(driver.find_outside([self.root], self.root, [self.exe], []), [])

    def test_closure_targets_include_presentbench2(self) -> None:
        tests = [("unit tests", "/b/presentmon_linux_unit_tests"), ("presentmon_isolated_x_test", "/b/iso")]
        targets = driver.closure_targets("/b/presentmon", "/b/presentbench2", "/b/probe", "/b/layer.so", tests)
        self.assertEqual([step for step, _path in targets], [
            "closure presentmon", "closure presentbench2", "closure probe", "closure layer",
            "closure unit tests", "closure presentmon_isolated_x_test"])
        self.assertIn(("closure presentbench2", "/b/presentbench2"), targets)

    def test_missing_unit_test_executable_is_reported(self) -> None:
        empty = os.path.join(self.tmp, "empty-tests")
        os.makedirs(empty)
        found, problems = driver.plan_test_executables(empty)
        self.assertEqual(found, [])
        self.assertEqual(len(problems), 1)
        self.assertIn(os.path.join(empty, "presentmon_linux_unit_tests"), problems[0])

    def test_present_unit_and_isolated_executables_are_found(self) -> None:
        tests_dir = os.path.join(self.tmp, "tests")
        os.makedirs(tests_dir)
        for name in ("presentmon_linux_unit_tests", "presentmon_isolated_stub_test"):
            path = os.path.join(tests_dir, name)
            with open(path, "w", encoding="ascii") as fh:
                fh.write("#!/bin/sh\n")
            os.chmod(path, 0o755)
        found, problems = driver.plan_test_executables(tests_dir)
        self.assertEqual(problems, [])
        self.assertEqual([label for label, _path in found], ["unit tests", "presentmon_isolated_stub_test"])

    def make_runner(self):
        """A Runner whose 'loader' is a shell stub that runs the executable it is given (no real sysroot loader)."""
        loader = os.path.join(self.root, driver.LOADER_REL)
        with open(loader, "w", encoding="ascii") as fh:
            fh.write('#!/bin/sh\nshift 3\nexec "$@"\n')
        os.chmod(loader, 0o755)
        return driver.Runner(self.root, None, self.layer)

    def write_step(self, body: str) -> str:
        path = os.path.join(self.tmp, "step.sh")
        with open(path, "w", encoding="ascii") as fh:
            fh.write("#!/bin/sh\n" + body)
        os.chmod(path, 0o755)
        return path

    def run_step_output(self, runner, exe: str) -> str:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            runner.run_step("step", exe, [], self.tmp)
        return out.getvalue()

    def test_failed_step_prints_stdout_and_stderr(self) -> None:
        exe = self.write_step("echo ASSERTION-ON-STDOUT\necho DIAGNOSTIC-ON-STDERR >&2\nexit 3\n")
        text = self.run_step_output(self.make_runner(), exe)
        self.assertIn("exit status 3", text)
        self.assertIn("ASSERTION-ON-STDOUT", text)
        self.assertIn("DIAGNOSTIC-ON-STDERR", text)

    def test_timed_out_step_kills_children_and_returns_promptly(self) -> None:
        # A background child inherits the output pipes; killing only the step would leave the drain waiting on it.
        exe = self.write_step("echo started\nsleep 30 &\nsleep 30\n")
        started = time.monotonic()
        with mock.patch.object(driver, "STEP_TIMEOUT", 1):
            text = self.run_step_output(self.make_runner(), exe)
        self.assertLess(time.monotonic() - started, 15)
        self.assertIn("timed out after 1s", text)
        self.assertIn("started", text)

    def test_exclusion_matches_reexecuting_sources(self) -> None:
        # Only the cases that re-execute /proc/self/exe may be excluded by tag; the tag set must match them exactly.
        tests_root = os.path.normpath(os.path.join(TESTS_DIR))
        reexec, tagged = set(), set()
        for dirpath, _dirs, files in os.walk(tests_root):
            for name in files:
                if not name.endswith((".cpp", ".h")):
                    continue
                path = os.path.join(dirpath, name)
                with open(path, encoding="utf-8", errors="replace") as fh:
                    text = fh.read()
                if "/proc/self/exe" in text:
                    reexec.add(os.path.relpath(path, tests_root))
                if any(f"[{tag}]" in text for tag in driver.EXCLUDED_UNIT_TAGS):
                    tagged.add(os.path.relpath(path, tests_root))
        self.assertTrue(reexec, "expected at least one source that re-executes /proc/self/exe")
        self.assertEqual(reexec, tagged)
        self.assertEqual(driver.UNIT_TEST_SPEC, "[ci]~[framework-log]~[framework-log-level]")


if __name__ == "__main__":
    unittest.main(verbosity=2)
