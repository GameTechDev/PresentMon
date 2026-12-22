#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Old-glibc runtime test for the portable release: run the outputs under the pinned sysroot's glibc 2.35 loader.

CLI: run-old-glibc-runtime-test.py --sysroot ROOT --presentmon EXE --presentbench2 EXE --layer SO --probe EXE
         [--tests-dir DIR]

Every executable is launched as [loader, "--library-path", "<ROOT>/usr/lib/x86_64-linux-gnu:<ROOT>/usr/lib",
"--inhibit-cache", exe, args...]. LD_LIBRARY_PATH is never used (it would leak into children that run under the host
loader).

Steps (all run, then exit 1 if any failed):
  0. Static closure: for --presentmon, --presentbench2, --probe, --layer and (with --tests-dir) the unit test executable
     and every presentmon_isolated_*_test, run the loader with --list and require every resolved object inside the
     sysroot. presentbench2 is only listed, never executed.
  1. presentmon --version exits 0 with output.
  2. probe <layer> exits 0 ("layer ok"): dlopen plus dlsym of vkNegotiateLoaderLayerInterfaceVersion.
  3. with --tests-dir: presentmon_linux_unit_tests and each presentmon_isolated_*_test with '[ci]' exit 0. A tests dir
     without the unit test executable is a failure, never a skipped step.

Dynamic check (steps 1, 2, 3): each launched process gets LD_DEBUG=files and LD_DEBUG_OUTPUT=<tmp>/ld. The loader writes
<tmp>/ld.<pid> for the launched process (and for its children, which are ignored). Every "calling init:" object in that
trace must be inside the sysroot, equal the executable or --layer, or sit under --tests-dir. This catches objects that
are loaded later with dlopen. The loader logs "calling init:" for every object it loads, including one that has no
initializer or constructor (checked against the glibc 2.35 loader), so such an object is seen too.

Limits (not worked around): the dynamic check covers only the launched process, not children it spawns; presentbench2
is not executed here.
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile

LOADER_REL = "usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"
LIBRARY_PATH_REL = ("usr/lib/x86_64-linux-gnu", "usr/lib")
STEP_TIMEOUT = 600
# Bound on collecting output after a timed-out step was killed.
DRAIN_TIMEOUT = 10
TEST_ENV = {"SteamAppId": "730", "SteamGameId": "730"}
# Tags of the unit test cases that re-execute /proc/self/exe to start a clean child process. Under an explicit loader
# launch that path names the loader itself, so these cases cannot run here; they run in the host-loader unit suite
# (ctest -L unit) instead. No other CI-tagged case carries these tags (tests/runtime_confinement_test.py checks that the
# sources containing them are exactly the sources that re-execute /proc/self/exe).
EXCLUDED_UNIT_TAGS = ("framework-log", "framework-log-level")
UNIT_TEST_SPEC = "[ci]" + "".join(f"~[{tag}]" for tag in EXCLUDED_UNIT_TAGS)
INIT_RE = re.compile(r"^\s*\d+:\s+calling init: (.*)$")


def parse_list_output(text: str) -> tuple[list[str], list[str]]:
    """Resolved object paths and unresolved names from `ld.so --list` output. Pure function."""
    paths: list[str] = []
    missing: list[str] = []
    for raw in text.splitlines():
        line = raw.strip()
        if not line or "linux-vdso" in line or "statically linked" in line:
            continue
        if "not found" in line:
            missing.append(line.split("=>", 1)[0].strip())
            continue
        if "=>" in line:
            target = line.split("=>", 1)[1].strip().split(" (0x", 1)[0].strip()
        else:
            target = line.split()[0]
        if target:
            paths.append(target)
    return paths, missing


def parse_trace_output(text: str, cwd: str) -> list[str]:
    """Object paths from the `calling init:` lines of one LD_DEBUG=files trace. Relative paths resolve against cwd."""
    paths: list[str] = []
    for line in text.splitlines():
        match = INIT_RE.match(line)
        if not match:
            continue
        target = match.group(1).strip()
        if not target:
            continue
        paths.append(target if os.path.isabs(target) else os.path.join(cwd, target))
    return paths


def _inside(path: str, root: str) -> bool:
    return path == root or path.startswith(root + os.sep)


def find_outside(paths: list[str], sysroot: str, allowed_files: list[str], allowed_prefixes: list[str]) -> list[str]:
    """Paths that are neither inside the sysroot, nor an allowed file, nor under an allowed prefix. Pure function.

    Symlinks are resolved, so a sysroot entry pointing outside the sysroot is an offender. Relative paths are offenders.
    """
    root = os.path.realpath(sysroot)
    allowed = {os.path.realpath(p) for p in allowed_files}
    prefixes = [os.path.realpath(p) for p in allowed_prefixes]
    offenders: list[str] = []
    for path in paths:
        if not os.path.isabs(path):
            offenders.append(path)
            continue
        real = os.path.realpath(path)
        if _inside(real, root) or real in allowed or any(_inside(real, pre) for pre in prefixes):
            continue
        if real not in offenders:
            offenders.append(real)
    return offenders


class Runner:
    """Launches processes through the sysroot loader and accumulates failures."""

    def __init__(self, sysroot: str, tests_dir: str | None, layer: str) -> None:
        self.sysroot = os.path.realpath(sysroot)
        self.loader = os.path.join(self.sysroot, LOADER_REL)
        library_path = ":".join(os.path.join(self.sysroot, rel) for rel in LIBRARY_PATH_REL)
        self.prefix = [self.loader, "--library-path", library_path, "--inhibit-cache"]
        self.tests_dir = os.path.realpath(tests_dir) if tests_dir else None
        self.layer = os.path.realpath(layer)
        self.failures: list[str] = []
        self.steps = 0

    def allowed_files(self, exe: str) -> list[str]:
        return [os.path.realpath(exe), self.layer]

    def allowed_prefixes(self) -> list[str]:
        return [self.tests_dir] if self.tests_dir else []

    def fail(self, step: str, message: str) -> None:
        self.failures.append(f"FAIL {step}: {message}")
        print(f"FAIL {step}: {message}")

    def closure_check(self, step: str, exe: str) -> None:
        """Step 0 for one executable: loader --list must resolve only inside the sysroot or to allowed files."""
        self.steps += 1
        cmd = [*self.prefix, "--list", exe]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=STEP_TIMEOUT, check=False)
        if proc.returncode != 0:
            self.fail(step, f"loader --list failed (exit {proc.returncode}): {proc.stderr.strip()}")
            return
        paths, missing = parse_list_output(proc.stdout)
        for name in missing:
            self.fail(step, f"loader cannot resolve {name} (not found in the sysroot search path)")
        for offender in find_outside(paths, self.sysroot, self.allowed_files(exe), self.allowed_prefixes()):
            self.fail(step, f"loaded outside the sysroot: {offender} (static closure)")

    def run_step(self, step: str, exe: str, args: list[str], cwd: str, env_extra: dict[str, str] | None = None,
                 expect_output: bool = False) -> None:
        """Dynamic step: run exe through the loader with LD_DEBUG=files and check the trace afterwards."""
        self.steps += 1
        trace_dir = tempfile.mkdtemp(prefix="pmon-ld-trace-")
        try:
            env = dict(os.environ)
            env.update(env_extra or {})
            env["LD_DEBUG"] = "files"
            env["LD_DEBUG_OUTPUT"] = os.path.join(trace_dir, "ld")
            cmd = [*self.prefix, exe, *args]
            # Own session: on timeout the whole process group is killed, so no child keeps the output pipes open.
            proc = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                    start_new_session=True)
            try:
                out, err = proc.communicate(timeout=STEP_TIMEOUT)
            except subprocess.TimeoutExpired:
                self.kill_group(proc)
                out, err = self.drain(proc)
                self.fail(step, f"timed out after {STEP_TIMEOUT}s")
                self.print_output(out, err)
                return
            if proc.returncode != 0:
                self.fail(step, f"exit status {proc.returncode}")
                self.print_output(out, err)
            elif expect_output and not out.strip():
                self.fail(step, "produced no output")
            trace_file = os.path.join(trace_dir, f"ld.{proc.pid}")
            if not os.path.isfile(trace_file):
                self.fail(step, "no loader trace produced (dynamic check cannot run)")
                return
            with open(trace_file, encoding="utf-8", errors="replace") as fh:
                paths = parse_trace_output(fh.read(), cwd)
            for offender in find_outside(paths, self.sysroot, self.allowed_files(exe), self.allowed_prefixes()):
                self.fail(step, f"loaded outside the sysroot: {offender} (dynamic trace)")
        finally:
            shutil.rmtree(trace_dir, ignore_errors=True)

    @staticmethod
    def kill_group(proc: subprocess.Popen) -> None:
        """SIGKILL the step's whole process group (the step runs in its own session)."""
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass

    @staticmethod
    def drain(proc: subprocess.Popen) -> tuple[str, str]:
        """Output left in the pipes after a kill, bounded so a stray holder of the pipes cannot hang the run."""
        try:
            return proc.communicate(timeout=DRAIN_TIMEOUT)
        except subprocess.TimeoutExpired:
            proc.kill()
            return "", "(output drain timed out)"

    @staticmethod
    def print_output(out: str, err: str) -> None:
        """Print captured stdout (Catch2 reports assertions there) and stderr of a failed step."""
        for label, text in (("stdout", out), ("stderr", err)):
            if text.strip():
                print(f"--- {label} ---")
                print(text.rstrip())
                print(f"--- end {label} ---")


def plan_test_executables(tests_dir: str) -> tuple[list[tuple[str, str]], list[str]]:
    """(found, problems): (label, path) for the unit test executable and each isolated test in tests_dir.

    The unit test executable is required; when it is missing the problem names its absolute path. Isolated tests are
    optional and simply not listed when absent.
    """
    found: list[tuple[str, str]] = []
    problems: list[str] = []
    unit = os.path.join(tests_dir, "presentmon_linux_unit_tests")
    if os.path.isfile(unit) and os.access(unit, os.X_OK):
        found.append(("unit tests", unit))
    else:
        problems.append(f"unit test executable not found or not executable: {os.path.abspath(unit)}")
    for path in sorted(glob.glob(os.path.join(tests_dir, "presentmon_isolated_*_test"))):
        if os.access(path, os.X_OK):
            found.append((os.path.basename(path), path))
    return found, problems


def closure_targets(presentmon: str, presentbench2: str, probe: str, layer: str,
                    tests: list[tuple[str, str]]) -> list[tuple[str, str]]:
    """(step, path) for the static closure check, in order: every shipped executable, the probe, and the tests."""
    targets = [("closure presentmon", presentmon), ("closure presentbench2", presentbench2),
               ("closure probe", probe), ("closure layer", layer)]
    targets += [(f"closure {label}", path) for label, path in tests]
    return targets


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run portable outputs under the pinned glibc 2.35 loader.")
    parser.add_argument("--sysroot", required=True, help="pinned sysroot root")
    parser.add_argument("--presentmon", required=True, help="presentmon executable")
    parser.add_argument("--presentbench2", required=True, help="presentbench2 executable (closure check only)")
    parser.add_argument("--layer", required=True, help="Vulkan layer shared object")
    parser.add_argument("--probe", required=True, help="layer probe executable (tests/portable/layer_probe.cpp)")
    parser.add_argument("--tests-dir", help="directory holding the unit and isolated test executables")
    args = parser.parse_args(argv)

    loader = os.path.join(os.path.realpath(args.sysroot), LOADER_REL)
    if not os.path.isfile(loader):
        print(f"run-old-glibc-runtime-test: sysroot loader not found: {loader}", file=sys.stderr)
        return 2
    runner = Runner(args.sysroot, args.tests_dir, args.layer)
    presentmon = os.path.realpath(args.presentmon)
    presentbench2 = os.path.realpath(args.presentbench2)
    probe = os.path.realpath(args.probe)
    layer = os.path.realpath(args.layer)
    tests: list[tuple[str, str]] = []
    if runner.tests_dir:
        tests, test_problems = plan_test_executables(runner.tests_dir)
        for problem in test_problems:
            runner.fail("tests-dir", problem)
    work_dir = runner.tests_dir or os.path.dirname(presentmon)

    # Step 0: static closure for every executable and the layer (the layer is checked as the object being loaded).
    for step, path in closure_targets(presentmon, presentbench2, probe, layer, tests):
        runner.closure_check(step, path)

    runner.run_step("presentmon --version", presentmon, ["--version"], work_dir, expect_output=True)
    runner.run_step("probe layer", probe, [layer], work_dir)
    for label, path in tests:
        spec = UNIT_TEST_SPEC if label == "unit tests" else "[ci]"
        runner.run_step(f"{label} {spec}", path, [spec], work_dir, env_extra=TEST_ENV)

    if runner.failures:
        print(f"run-old-glibc-runtime-test: {len(runner.failures)} failure(s) in {runner.steps} step(s)")
        return 1
    print(f"OK run-old-glibc-runtime-test ({runner.steps} steps under glibc 2.35)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
