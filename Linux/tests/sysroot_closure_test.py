#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Hermetic tests for scripts/portable/sysroot_closure.py (synthetic Packages graphs, no network, no apt).

The last case reads the committed manifest: it must never carry an interpreter, package manager or archiver.
"""

from __future__ import annotations

import os
import sys
import unittest

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PORTABLE_DIR = os.path.normpath(os.path.join(TESTS_DIR, "..", "scripts", "portable"))
sys.path.insert(0, PORTABLE_DIR)

import sysroot_closure  # noqa: E402
import sysroot_manifest  # noqa: E402


def graph(**stanzas: dict[str, str]) -> dict[str, dict[str, str]]:
    """Resolved set F from keyword stanzas: '_' stands for '-' in package names and Debian field names."""
    fixed = {}
    for name, fields in stanzas.items():
        fixed[name.replace("_", "-")] = {key.replace("_", "-"): value for key, value in fields.items()}
    return fixed


class ParseDependsTest(unittest.TestCase):
    def test_parse_depends(self) -> None:
        field = "libc6 (>= 2.34), libgcc-s1 [amd64], foo:any | bar (= 1) <!nocheck>, baz"
        self.assertEqual(sysroot_closure.parse_depends(field), [["libc6"], ["libgcc-s1"], ["foo", "bar"], ["baz"]])
        self.assertEqual(sysroot_closure.parse_depends(""), [])
        self.assertEqual(sysroot_closure.parse_depends("   "), [])

    def test_parse_packages_index_folds_continuations(self) -> None:
        text = ("Package: a\nVersion: 1\nDepends: b,\n c\n\n"
                "Package: b\nVersion: 2\nFilename: pool/b_2_amd64.deb\n")
        stanzas = sysroot_closure.parse_packages_index(text)
        self.assertEqual([s["Package"] for s in stanzas], ["a", "b"])
        self.assertEqual(sysroot_closure.parse_depends(stanzas[0]["Depends"]), [["b"], ["c"]])
        self.assertEqual(stanzas[1]["Filename"], "pool/b_2_amd64.deb")


class MinimalClosureTest(unittest.TestCase):
    def test_cut_points_remove_subtrees(self) -> None:
        # libc6-dev -> libnsl-dev -> libtirpc -> krb5 -> libssl3 -> debconf -> perl-base -> dpkg -> tar.
        resolved = graph(
            app={"Depends": "libc6-dev, libc6"},
            libc6_dev={"Depends": "libc6, libnsl-dev, libc-dev-bin"},
            libc6={},
            libc_dev_bin={},
            libnsl_dev={"Depends": "libtirpc-dev"},
            libtirpc_dev={"Depends": "libkrb5-3"},
            libkrb5_3={"Depends": "libssl3"},
            libssl3={"Depends": "debconf"},
            debconf={"Depends": "perl-base"},
            perl_base={"Depends": "dpkg"},
            dpkg={"Depends": "tar"},
            tar={},
        )
        excluded = {"libnsl-dev", "libc-dev-bin"}
        kept, parent = sysroot_closure.minimal_closure(["app"], resolved, excluded)
        self.assertEqual(kept, ["app", "libc6", "libc6-dev"])
        for subtree in ("libtirpc-dev", "libkrb5-3", "libssl3", "debconf", "perl-base", "dpkg", "tar", "libnsl-dev"):
            self.assertNotIn(subtree, kept)
        self.assertEqual(parent["libc6-dev"], "app")
        # Without the cut, the same graph reaches the tool packages and the guard names them.
        kept_all, parent_all = sysroot_closure.minimal_closure(["app"], resolved, {"libc-dev-bin"})
        self.assertIn("tar", kept_all)
        violations = sysroot_closure.tool_violations(["app"], kept_all, parent_all)
        self.assertIn("perl-base (pulled in by debconf)", violations)

    def test_first_resolvable_alternative_and_provides(self) -> None:
        resolved = graph(
            app={"Depends": "vdep | other"},
            real_pkg={"Provides": "vdep (= 1)"},
            other={},
        )
        kept, parent = sysroot_closure.minimal_closure(["app"], resolved, set())
        self.assertEqual(kept, ["app", "real-pkg"])
        self.assertEqual(parent["real-pkg"], "app")
        self.assertNotIn("other", kept)

        resolved = graph(app={"Depends": "missing | other"}, other={})
        kept, _parent = sysroot_closure.minimal_closure(["app"], resolved, set())
        self.assertEqual(kept, ["app", "other"])

    def test_excluded_alternative_clause_is_skipped(self) -> None:
        # The first alternative names an excluded package: the whole clause is skipped, the second alternative unused.
        resolved = graph(app={"Depends": "bad | good"}, bad={}, good={})
        kept, _parent = sysroot_closure.minimal_closure(["app"], resolved, {"bad"})
        self.assertEqual(kept, ["app"])

    def test_dependencies_outside_the_resolved_set_are_ignored(self) -> None:
        resolved = graph(app={"Depends": "not-in-f, libc6"}, libc6={})
        kept, _parent = sysroot_closure.minimal_closure(["app"], resolved, set())
        self.assertEqual(kept, ["app", "libc6"])

    def test_missing_root_is_an_error(self) -> None:
        with self.assertRaises(sysroot_closure.ClosureError) as ctx:
            sysroot_closure.minimal_closure(["nope"], graph(app={}), set())
        self.assertIn("nope", str(ctx.exception))

    def test_excluded_root_is_an_error(self) -> None:
        with self.assertRaises(sysroot_closure.ClosureError) as ctx:
            sysroot_closure.minimal_closure(["app"], graph(app={}), {"app"})
        self.assertIn("app", str(ctx.exception))


class ToolGuardTest(unittest.TestCase):
    def test_tool_package_fails_naming_parent(self) -> None:
        resolved = graph(app={"Depends": "debconf"}, debconf={"Depends": "perl-base"}, perl_base={})
        kept, parent = sysroot_closure.minimal_closure(["app"], resolved, set())
        self.assertEqual(sysroot_closure.tool_violations(["app"], kept, parent),
                         ["debconf (pulled in by app)", "perl-base (pulled in by debconf)"])

    def test_tool_top_level_fails(self) -> None:
        self.assertEqual(sysroot_closure.tool_violations(["tar"], ["tar"], {}), ["tar (top-level)"])

    def test_tool_patterns_do_not_flag_runtime_libs(self) -> None:
        runtime = ["libc6", "libffi8", "libwayland-client0", "libxcb1", "libbsd0"]
        self.assertEqual(sysroot_closure.find_tool_packages(runtime), [])
        tools = ["debconf", "dpkg", "libperl5.34", "libpython3.10-stdlib", "perl-base", "python3-minimal", "tar"]
        self.assertEqual(sysroot_closure.find_tool_packages(tools + runtime), sorted(tools))

    def test_committed_manifest_has_no_tool_packages(self) -> None:
        manifest = sysroot_manifest.load(os.path.join(PORTABLE_DIR, "sysroot.manifest"))
        names = [package.name for package in manifest.packages]
        self.assertEqual(sysroot_closure.find_tool_packages(names), [])
        self.assertNotIn("python3", names)


if __name__ == "__main__":
    unittest.main(verbosity=2)
