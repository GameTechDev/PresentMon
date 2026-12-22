#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Deploy gate failure path, run against a fake repository.

The real scripts/deploy-presentmon.sh is copied verbatim into a temporary repository together
with the real scripts/portable tree and layer export map. Build products are synthetic ELF
files; cmake and build-product.sh are stubs on PATH. A glibc ceiling violation must stop the
deploy before any tarball, dist/ history entry, or staging directory survives.

The deploy also checks its own configure result: a build tree whose CMakeCache.txt is not a
portable configuration must stop the deploy before the build step runs.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
REAL_REPO = os.path.normpath(os.path.join(TESTS_DIR, ".."))
sys.path.insert(0, TESTS_DIR)

from portable_elf_fixtures import build_elf  # noqa: E402

DEPLOY_SCRIPT = os.path.join(REAL_REPO, "scripts", "deploy-presentmon.sh")
VERSION = "0.5.0"
PRERELEASE = "gatefail.1"
FULL_VERSION = f"{VERSION}-{PRERELEASE}"
CLEAN_LAYER_SYMBOLS = (("vkNegotiateLoaderLayerInterfaceVersion", "global", "default"),
                       ("vkGetInstanceProcAddr", "global", "default"),
                       ("vkGetDeviceProcAddr", "global", "default"),
                       ("vkCreateInstance", "global", "default"),
                       ("vkCreateDevice", "global", "default"))
GATE_FAILED = "deploy: glibc compatibility gate failed; nothing was packed (staging removed)"
# The sysroot cache directory a portable build tree records on its first configure (the fake repository's cache line).
RECORDED_CACHE = "/recorded/sysroot-cache"


def _read_bytes(path: str) -> bytes:
    """Return the full contents of a file."""
    with open(path, "rb") as f:
        return f.read()


def _write(path: str, data: bytes, mode: int = 0o644) -> None:
    """Create parent directories, write data, and set the file mode."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    os.chmod(path, mode)


def _write_text(path: str, text: str, mode: int = 0o644) -> None:
    """Create parent directories, write text, and set the file mode."""
    _write(path, text.encode(), mode)


def _portable_cache(repo: str) -> str:
    """CMakeCache.txt lines of a portable configuration (what the preset configure produces)."""
    return ("PMON_PORTABLE:BOOL=ON\n"
            f"CMAKE_TOOLCHAIN_FILE:FILEPATH={repo}/cmake/PmonPortableToolchain.cmake\n"
            "CMAKE_CXX_FLAGS:STRING=--gcc-install-dir=/sysroot/usr/lib/gcc/x86_64-linux-gnu/15\n"
            f"PMON_SYSROOT_CACHE_DIR:PATH={RECORDED_CACHE}\n")


def _bad_presentmon() -> bytes:
    """An executable that requires GLIBC_2.43, above the 2.35 portable baseline."""
    return build_elf(needed=("libc.so.6",),
                     verneed={"libc.so.6": ["GLIBC_2.2.5", "GLIBC_2.43"]},
                     undefined=(("qsort", ("libc.so.6", "GLIBC_2.43")),))


def _clean_executable() -> bytes:
    """An executable that needs only glibc 2.2.5 symbols."""
    return build_elf(needed=("libc.so.6",),
                     verneed={"libc.so.6": ["GLIBC_2.2.5"]},
                     undefined=(("malloc", ("libc.so.6", "GLIBC_2.2.5")),))


def _clean_layer() -> bytes:
    """A layer exporting only the names listed in the real layer export map."""
    return build_elf(needed=("libc.so.6", "libvulkan.so.1"),
                     verneed={"libc.so.6": ["GLIBC_2.2.5"]},
                     undefined=(("malloc", ("libc.so.6", "GLIBC_2.2.5")),),
                     defined=CLEAN_LAYER_SYMBOLS)


class DeployGateFailureTest(unittest.TestCase):
    """Each test builds its own fake repository in a private temporary directory."""

    def setUp(self) -> None:
        self._tmp = tempfile.mkdtemp(prefix="pmon-deploy-gate-")
        self.repo = os.path.join(self._tmp, "repo")
        self.marker = os.path.join(self._tmp, "build-ran")
        self.cmake_log = os.path.join(self._tmp, "cmake-args.log")
        self.bin_dir = os.path.join(self._tmp, "bin")
        self.home = os.path.join(self._tmp, "home")
        os.makedirs(self.home)
        self._build_fake_repo()

    def tearDown(self) -> None:
        shutil.rmtree(self._tmp, ignore_errors=True)

    def _build_fake_repo(self) -> None:
        """Copy the real deploy script and portable tools, then add stubs and synthetic products."""
        _write(os.path.join(self.repo, "scripts", "deploy-presentmon.sh"), _read_bytes(DEPLOY_SCRIPT), 0o755)
        shutil.copytree(os.path.join(REAL_REPO, "scripts", "portable"),
                        os.path.join(self.repo, "scripts", "portable"),
                        ignore=shutil.ignore_patterns("__pycache__"))
        _write(os.path.join(self.repo, "PresentMon", "shared", "VulkanLayer", "layer-exports.map"),
               _read_bytes(os.path.join(REAL_REPO, "PresentMon", "shared", "VulkanLayer", "layer-exports.map")))
        _write_text(os.path.join(self.repo, "VERSION"), VERSION + "\n")
        _write_text(os.path.join(self.repo, "scripts", "build-product.sh"),
                    f"#!/usr/bin/env bash\ntouch \"{self.marker}\"\nexit 0\n", 0o755)
        for rel in ("scripts/package/install.sh", "scripts/package/uninstall.sh",
                    "scripts/install-powercap-rapl-permissions.sh", "scripts/install-input-group-permissions.sh"):
            _write_text(os.path.join(self.repo, rel), "#!/bin/sh\n", 0o755)
        _write_text(os.path.join(self.repo, "scripts", "udev", "99-powercap-intel-rapl.rules"), "# stub\n")
        _write_text(os.path.join(self.repo, "docs", "QUICKSTART.md"), "# stub\n")
        _write_text(os.path.join(self.repo, "docs", "USER_GUIDE.md"), "# stub\n")
        _write_text(os.path.join(self.bin_dir, "cmake"), f"#!/bin/sh\necho \"$@\" >> '{self.cmake_log}'\nexit 0\n", 0o755)

        build = os.path.join(self.repo, "build", "portable-release")
        _write(os.path.join(build, "presentmon"), _bad_presentmon(), 0o755)
        _write(os.path.join(build, "presentbench2"), _clean_executable(), 0o755)
        _write(os.path.join(build, "vklayer", "libpmon_vulkan_layer.so"), _clean_layer(), 0o755)
        _write_text(os.path.join(build, "vklayer", "VkLayer_PresentMon.json"), "{}\n")
        _write_text(os.path.join(build, "pmon_layer_probe"), "#!/bin/sh\nexit 0\n", 0o755)
        _write_text(os.path.join(build, "CMakeCache.txt"), _portable_cache(self.repo))

    def _run_deploy(self, extra_env: dict | None = None) -> subprocess.CompletedProcess:
        """Run the fake repository's deploy script with the stub cmake first on PATH."""
        env = {
            "PATH": self.bin_dir + os.pathsep + os.environ.get("PATH", "/usr/bin:/bin"),
            "HOME": self.home,
            "LANG": "C",
        }
        if extra_env:
            env.update(extra_env)
        return subprocess.run(["bash", os.path.join(self.repo, "scripts", "deploy-presentmon.sh"),
                               "--prerelease", PRERELEASE],
                              cwd=self.repo, env=env, capture_output=True, text=True, timeout=120)

    def _assert_nothing_packed(self) -> None:
        """No tarball, no deploy history, and no staging directory may remain under dist/."""
        dist = os.path.join(self.repo, "dist")
        if os.path.isdir(dist):
            for root, _dirs, files in os.walk(dist):
                for name in files:
                    self.assertFalse(name.endswith(".tar.gz") or name.endswith(".tar.gz.gpg"),
                                     f"unexpected package in {root}: {name}")
        self.assertFalse(os.path.exists(os.path.join(dist, "deploy-history.json")))
        self.assertFalse(os.path.exists(os.path.join(dist, "staging", f"presentmon-{FULL_VERSION}")))

    def test_gate_failure_leaves_no_tarball_or_history(self) -> None:
        """A glibc ceiling violation fails the deploy with nothing packed and staging removed."""
        result = self._run_deploy()
        combined = result.stdout + result.stderr
        self.assertEqual(result.returncode, 1, combined)
        self.assertIn(GATE_FAILED, combined)
        self.assertIn("GLIBC_2.43", combined)
        self.assertTrue(os.path.exists(self.marker), "a portable cache must reach the build step")
        self._assert_nothing_packed()

    def test_non_portable_configuration_stops_before_build(self) -> None:
        """Each non-portable CMakeCache.txt stops the deploy before the build step, naming the problem."""
        cache = os.path.join(self.repo, "build", "portable-release", "CMakeCache.txt")
        no_toolchain = "PMON_PORTABLE:BOOL=ON\nCMAKE_CXX_FLAGS:STRING=--gcc-install-dir=/sysroot/x\n"
        no_flags = (f"PMON_PORTABLE:BOOL=ON\nCMAKE_TOOLCHAIN_FILE:FILEPATH={self.repo}/cmake/PmonPortableToolchain.cmake\n"
                    "CMAKE_CXX_FLAGS:STRING=\n")
        # The first case is the cache CMake leaves after discarding it.
        no_cache_dir = (f"PMON_PORTABLE:BOOL=ON\nCMAKE_TOOLCHAIN_FILE:FILEPATH={self.repo}/cmake/PmonPortableToolchain.cmake\n"
                        "CMAKE_CXX_FLAGS:STRING=--gcc-install-dir=/sysroot/usr/lib/gcc/x86_64-linux-gnu/15\n")
        empty_cache_dir = no_cache_dir + "PMON_SYSROOT_CACHE_DIR:PATH=\n"
        cases = (("discarded cache", "PMON_PORTABLE:BOOL=OFF\nCMAKE_CXX_FLAGS:STRING=\n", "PMON_PORTABLE is not ON"),
                 ("no toolchain line", no_toolchain, "CMAKE_TOOLCHAIN_FILE is not cmake/PmonPortableToolchain.cmake"),
                 ("no sysroot gcc flag", no_flags, "CMAKE_CXX_FLAGS lacks --gcc-install-dir"),
                 ("no recorded cache directory", no_cache_dir, "PMON_SYSROOT_CACHE_DIR is not recorded"),
                 ("empty recorded cache directory", empty_cache_dir, "PMON_SYSROOT_CACHE_DIR is not recorded"),
                 ("cache deleted", None, "no CMakeCache.txt"))
        for name, text, problem in cases:
            with self.subTest(case=name):
                if os.path.exists(self.marker):
                    os.remove(self.marker)
                if text is None:
                    os.remove(cache)
                else:
                    _write_text(cache, text)
                result = self._run_deploy()
                combined = result.stdout + result.stderr
                self.assertEqual(result.returncode, 1, combined)
                self.assertIn(f"is not a portable configuration ({problem})", combined)
                self.assertFalse(os.path.exists(self.marker), "the build step must not run")
                self._assert_nothing_packed()

    def test_configure_forces_tests_and_presentbench2_on(self) -> None:
        """The release configure never inherits a cached OFF for the tests, probe, or presentbench2."""
        self._run_deploy()
        with open(self.cmake_log, encoding="utf-8") as fh:
            args = fh.read()
        self.assertIn("-DBUILD_TESTING=ON", args)
        self.assertIn("-DPMON_BUILD_PRESENTBENCH2=ON", args)
        self.assertNotIn("CMAKE_CXX_COMPILER", args)

    def test_deploy_cxx_selects_the_configure_compiler(self) -> None:
        """PMON_DEPLOY_CXX is passed as the compiler on the deploy configure."""
        self._run_deploy({"PMON_DEPLOY_CXX": "clang++-21"})
        with open(self.cmake_log, encoding="utf-8") as fh:
            self.assertIn("-DCMAKE_CXX_COMPILER=clang++-21", fh.read())

    def test_sysroot_setup_failure_removes_staging(self) -> None:
        """A failing sysroot.py ensure is reported and cleans staging like the other portable checks."""
        _write(os.path.join(self.repo, "build", "portable-release", "presentmon"), _clean_executable(), 0o755)
        _write_text(os.path.join(self.repo, "scripts", "portable", "sysroot.py"),
                    "import sys\nprint('stub: sysroot acquisition failed', file=sys.stderr)\nsys.exit(1)\n")
        result = self._run_deploy()
        combined = result.stdout + result.stderr
        self.assertEqual(result.returncode, 1, combined)
        self.assertIn("deploy: sysroot setup failed; nothing was packed (staging removed)", combined)
        self._assert_nothing_packed()

    def test_runtime_check_uses_the_recorded_sysroot_cache(self) -> None:
        """The runtime check asks the sysroot tool for the recorded directory, not the calling environment's."""
        sysroot_log = os.path.join(self._tmp, "sysroot-args.log")
        _write(os.path.join(self.repo, "build", "portable-release", "presentmon"), _clean_executable(), 0o755)
        _write_text(os.path.join(self.repo, "scripts", "portable", "sysroot.py"),
                    "import sys\n"
                    f"with open({sysroot_log!r}, 'a') as fh:\n"
                    "    fh.write(' '.join(sys.argv[1:]) + '\\n')\n"
                    "sys.exit(1)\n")
        result = self._run_deploy({"PMON_SYSROOT_CACHE_DIR": "/some/other/cache"})
        combined = result.stdout + result.stderr
        self.assertEqual(result.returncode, 1, combined)
        self.assertIn("deploy: sysroot setup failed; nothing was packed (staging removed)", combined)
        with open(sysroot_log, encoding="utf-8") as fh:
            calls = fh.read().splitlines()
        self.assertIn(f"path --cache-dir {RECORDED_CACHE}", calls, calls)
        self.assertFalse(any("/some/other/cache" in call for call in calls), calls)
        self._assert_nothing_packed()

    def test_script_writes_min_glibc_before_the_manifest(self) -> None:
        """MIN_GLIBC is written from min_glibc before manifest.txt and SHA256SUMS list the package."""
        text = _read_bytes(DEPLOY_SCRIPT).decode("utf-8")
        write = text.find('printf \'%s\\n\' "${min_glibc}" >"${stage_dir}/MIN_GLIBC"')
        self.assertNotEqual(write, -1, "deploy must write MIN_GLIBC from min_glibc")
        self.assertLess(write, text.find(">manifest.txt"))
        self.assertLess(write, text.find(">SHA256SUMS"))

    def test_substitution_variable_has_no_effect(self) -> None:
        """An environment variable naming a clean binary does not replace the gated presentmon."""
        clean = os.path.join(self._tmp, "clean-presentmon")
        _write(clean, _clean_executable(), 0o755)
        result = self._run_deploy({"PMON_DEPLOY_TEST_PRESENTMON": clean})
        combined = result.stdout + result.stderr
        self.assertEqual(result.returncode, 1, combined)
        self.assertIn(GATE_FAILED, combined)
        self.assertNotIn("TEST HOOK", combined)
        self._assert_nothing_packed()

    def test_script_has_no_substitution_input(self) -> None:
        """The deploy script reads no test hook and stages build/portable-release/presentmon only."""
        text = _read_bytes(DEPLOY_SCRIPT).decode("utf-8")
        self.assertNotIn("PMON_DEPLOY_TEST", text)
        self.assertNotIn("TEST HOOK", text)
        self.assertIn('presentmon_bin="${build_dir}/presentmon"', text)
        self.assertNotIn("presentmon_bin=", text.replace('presentmon_bin="${build_dir}/presentmon"', ""))


if __name__ == "__main__":
    unittest.main()
