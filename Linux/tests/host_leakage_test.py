#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Hermetic tests for scripts/portable/check-host-leakage.py (synthetic compile_commands.json, no compiler, no network).

Each rule has a violating case that names the offender and a compliant case that passes.
"""

from __future__ import annotations

import importlib.util
import json
import os
import shutil
import sys
import tempfile
import unittest

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PORTABLE_DIR = os.path.normpath(os.path.join(TESTS_DIR, "..", "scripts", "portable"))
# The check imports the sysroot acquisition tool (GCC_RELEASE_DIR) from this directory.
sys.path.insert(0, PORTABLE_DIR)


def _load_leakage():
    """The check has a hyphenated file name, so load it by path."""
    spec = importlib.util.spec_from_file_location("check_host_leakage", os.path.join(PORTABLE_DIR, "check-host-leakage.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


leakage = _load_leakage()


class HostLeakageTest(unittest.TestCase):
    """Builds a fake source, build, sysroot and host tree, and writes compile_commands.json for each case."""

    def setUp(self) -> None:
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="pmon-host-leakage-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.src = os.path.join(self.tmp, "src")
        self.build = os.path.join(self.tmp, "build")
        self.root = os.path.join(self.tmp, "sysroot")
        self.resource = os.path.join(self.tmp, "resource")
        for path in (self.src, self.build, self.resource,
                     os.path.join(self.root, "usr", "include", "x86_64-linux-gnu"),
                     os.path.join(self.root, "usr", "lib", "x86_64-linux-gnu", "pkgconfig"),
                     os.path.join(self.tmp, "opt", "host-include")):
            os.makedirs(path, exist_ok=True)

    def write_commands(self, commands: list[tuple[str, str]], directory: str | None = None) -> None:
        """commands: (source file name, full compile command). The directory defaults to the build tree."""
        entries = [{"directory": directory or self.build, "file": name, "command": command}
                   for name, command in commands]
        with open(os.path.join(self.build, "compile_commands.json"), "w", encoding="utf-8") as fh:
            json.dump(entries, fh)

    def explicit_problems(self) -> list[str]:
        return leakage.check_explicit_sysroot_include(self.build, self.root)

    def assert_offender(self, command: str, source: str, directory: str | None = None) -> None:
        self.write_commands([(source, command)], directory=directory)
        problems = self.explicit_problems()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(source, problems[0])
        self.assertIn("explicit sysroot system include", problems[0])

    def test_joined_isystem_of_sysroot_usr_include_fails(self) -> None:
        self.assert_offender(f"clang++ -I{self.root}/usr/include -c a.cpp", "joined.cpp")

    def test_separate_isystem_of_sysroot_usr_include_fails(self) -> None:
        self.assert_offender(f"clang++ -isystem {self.root}/usr/include -c a.cpp", "separate.cpp")

    def test_cxx_isystem_of_sysroot_usr_include_fails(self) -> None:
        self.assert_offender(f"clang++ -cxx-isystem {self.root}/usr/include -c a.cpp", "cxx.cpp")

    def test_dotdot_spelling_of_sysroot_usr_include_fails(self) -> None:
        # The pkg-config spelling that resolves to the sysroot usr/include (through pkgconfig/../../../include).
        spelled = f"{self.root}/usr/lib/x86_64-linux-gnu/pkgconfig/../../../include"
        self.assert_offender(f"clang++ -isystem {spelled} -c a.cpp", "dotdot.cpp")

    def test_relative_spelling_resolved_against_directory_fails(self) -> None:
        rel = os.path.relpath(os.path.join(self.root, "usr", "include"), self.build)
        self.assert_offender(f"clang++ -I{rel} -c a.cpp", "relative.cpp")

    def test_symlink_to_sysroot_usr_include_fails(self) -> None:
        link = os.path.join(self.tmp, "include-link")
        os.symlink(os.path.join(self.root, "usr", "include"), link)
        self.assert_offender(f"clang++ -isystem {link} -c a.cpp", "symlink.cpp")

    def test_iwithsysroot_usr_include_fails(self) -> None:
        self.assert_offender("clang++ -iwithsysroot /usr/include -c a.cpp", "withsysroot.cpp")

    def test_clean_compile_command_passes(self) -> None:
        self.write_commands([(
            "clean.cpp",
            f"clang++ -I{self.src}/include -I{self.build}/generated "
            f"-isystem {self.root}/usr/include/x86_64-linux-gnu -c clean.cpp")])
        self.assertEqual(self.explicit_problems(), [])

    def test_host_include_directory_fails_naming_the_directory(self) -> None:
        host = os.path.join(self.tmp, "opt", "host-include")
        self.write_commands([("host.cpp", f"clang++ -I{host} -c host.cpp")])
        roots = [self.root, self.src, self.build, self.resource]
        problems = leakage.check_compile_commands(self.build, roots)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(host, problems[0])
        self.assertIn("host.cpp", problems[0])

    def test_source_build_and_sysroot_roots_pass_the_roots_check(self) -> None:
        self.write_commands([("roots.cpp", f"clang++ -I{self.src}/include -I{self.build}/gen "
                                           f"-isystem {self.root}/usr/include/x86_64-linux-gnu -c roots.cpp")])
        roots = [self.root, self.src, self.build, self.resource]
        self.assertEqual(leakage.check_compile_commands(self.build, roots), [])

    def test_iwithsysroot_is_not_a_host_root_violation(self) -> None:
        # -iwithsysroot values are sysroot-relative: the roots check ignores them (the explicit rule decides).
        self.write_commands([("rel.cpp", "clang++ -iwithsysroot /usr/include/x86_64-linux-gnu -c rel.cpp")])
        roots = [self.root, self.src, self.build, self.resource]
        self.assertEqual(leakage.check_compile_commands(self.build, roots), [])

    def roots_problems(self) -> list[str]:
        roots = [self.root, self.src, self.build, self.resource]
        return leakage.check_compile_commands(self.build, roots)

    def test_symlink_inside_source_tree_to_host_include_fails(self) -> None:
        host = os.path.join(self.tmp, "opt", "host-include")
        link = os.path.join(self.src, "include-link")
        os.symlink(host, link)
        self.write_commands([("link.cpp", f"clang++ -I{link} -c link.cpp")])
        problems = self.roots_problems()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(host, problems[0])

    def test_joined_gcc_install_dir_outside_roots_fails(self) -> None:
        host = os.path.join(self.tmp, "opt", "host-gcc")
        self.write_commands([("gcc.cpp", f"clang++ --gcc-install-dir={host} -c gcc.cpp")])
        problems = self.roots_problems()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(host, problems[0])

    def test_separate_gcc_install_dir_outside_roots_fails(self) -> None:
        host = os.path.join(self.tmp, "opt", "host-gcc")
        self.write_commands([("gcc.cpp", f"clang++ --gcc-install-dir {host} -c gcc.cpp")])
        problems = self.roots_problems()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(host, problems[0])

    def test_gcc_install_dir_inside_sysroot_passes(self) -> None:
        self.write_commands([("gcc.cpp", f"clang++ --gcc-install-dir={self.root}/usr/lib/gcc/x86_64-linux-gnu/15 "
                                         "-c gcc.cpp")])
        self.assertEqual(self.roots_problems(), [])

    def write_ninja(self, text: str) -> list[str]:
        with open(os.path.join(self.build, "build.ninja"), "w", encoding="utf-8") as fh:
            fh.write(text)
        return leakage.check_build_ninja(self.build, [self.root, self.src, self.build, self.resource])

    def test_bare_host_archive_operand_fails(self) -> None:
        host = os.path.join(self.tmp, "opt", "libfoo.a")
        problems = self.write_ninja(f"  LINK_LIBRARIES = {host} -lm\n")
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(host, problems[0])

    def test_bare_archive_operands_inside_roots_pass(self) -> None:
        problems = self.write_ninja(f"  LINK_LIBRARIES = {self.root}/usr/lib/x86_64-linux-gnu/libfoo.a "
                                    f"{self.build}/libbar.so.1 libcpp.a\n")
        self.assertEqual(problems, [])

    def test_forwarded_linker_search_path_outside_roots_fails(self) -> None:
        host = os.path.join(self.tmp, "opt", "host-lib")
        for spelling in (f"-Wl,-L,{host}", f"-Wl,-L{host}", f"-Xlinker -L -Xlinker {host}"):
            with self.subTest(spelling=spelling):
                problems = self.write_ninja(f"  LINK_FLAGS = {spelling}\n")
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(host, problems[0])

    def test_forwarded_library_operand_outside_roots_fails(self) -> None:
        host = os.path.join(self.tmp, "opt", "libfoo.a")
        for spelling in (f"-Wl,{host}", f"-Wl,--whole-archive,{host}", f"-Xlinker {host}"):
            with self.subTest(spelling=spelling):
                problems = self.write_ninja(f"  LINK_FLAGS = {spelling}\n")
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(host, problems[0])

    def test_forwarded_linker_arguments_inside_roots_pass(self) -> None:
        problems = self.write_ninja(f"  LINK_FLAGS = -Wl,-rpath,$ORIGIN/../lib -Wl,-L,{self.root}/usr/lib "
                                    f"-Wl,{self.build}/libbar.a -Wl,-soname,libx.so.1 -Wl,--as-needed\n")
        self.assertEqual(problems, [])

    def test_iwithsysroot_escaping_the_sysroot_fails(self) -> None:
        self.write_commands([("escape.cpp", "clang++ -iwithsysroot /../../../../../../usr/include -c escape.cpp")])
        problems = self.explicit_problems()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("escape.cpp", problems[0])
        self.assertIn("escapes the sysroot", problems[0])

    def test_iwithsysroot_inside_the_sysroot_passes(self) -> None:
        self.write_commands([("ok.cpp", "clang++ -iwithsysroot /usr/include/x86_64-linux-gnu -c ok.cpp")])
        self.assertEqual(self.explicit_problems(), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
