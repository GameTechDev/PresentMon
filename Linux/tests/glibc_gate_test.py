#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Hermetic tests for scripts/portable/check-glibc-compat.py using synthetic ELF fixtures (no toolchain, no network).

Each gate rule has a violating fixture that fails and a compliant fixture that passes. Output is captured in-process.
"""

from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import os
import shutil
import struct
import sys
import tempfile
import unittest

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PORTABLE_DIR = os.path.normpath(os.path.join(TESTS_DIR, "..", "scripts", "portable"))
sys.path.insert(0, PORTABLE_DIR)
sys.path.insert(0, TESTS_DIR)

from portable_elf_fixtures import ET_REL, build_elf  # noqa: E402


def _load_gate():
    """The gate script has a hyphenated file name, so load it by path."""
    spec = importlib.util.spec_from_file_location("check_glibc_compat", os.path.join(PORTABLE_DIR, "check-glibc-compat.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


check_glibc_compat = _load_gate()

LAYER = "libpmon_vulkan_layer.so"
CLEAN_LAYER_SYMBOLS = (("vkNegotiateLoaderLayerInterfaceVersion", "global", "default"),
                       ("vkGetInstanceProcAddr", "global", "default"),
                       ("vkGetDeviceProcAddr", "global", "default"),
                       ("vkCreateInstance", "global", "default"),
                       ("vkCreateDevice", "global", "default"))


def _clean_library(**overrides: object) -> bytes:
    """A library that needs only allowlisted libraries and glibc 2.2.5 and 2.35 versions."""
    kwargs: dict = {
        "needed": ("libc.so.6", "libvulkan.so.1"),
        "verneed": {"libc.so.6": ["GLIBC_2.2.5", "GLIBC_2.35"]},
        "undefined": (("malloc", ("libc.so.6", "GLIBC_2.2.5")), ("qsort", ("libc.so.6", "GLIBC_2.35"))),
    }
    kwargs.update(overrides)
    return build_elf(**kwargs)


class GlibcGateTest(unittest.TestCase):
    """Each test runs the gate CLI on fixtures in a private temp directory."""

    def setUp(self) -> None:
        self.tmp = tempfile.mkdtemp(prefix="pmon-glibc-gate-test-")
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def write(self, name: str, data: bytes, subdir: str = "") -> str:
        directory = os.path.join(self.tmp, subdir)
        os.makedirs(directory, exist_ok=True)
        path = os.path.join(directory, name)
        with open(path, "wb") as fh:
            fh.write(data)
        return path

    def gate(self, *paths: str, recursive: bool = False, extra: tuple[str, ...] = ()) -> tuple[int, str]:
        argv = [*extra, *(["--recursive"] if recursive else []), *paths]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check_glibc_compat.main(argv)
        return code, out.getvalue()

    def test_clean_library_passes(self) -> None:
        path = self.write("libclean.so.1", _clean_library())
        code, out = self.gate(path)
        self.assertEqual(code, 0, out)
        self.assertIn("OK 1 files", out)

    def test_ceiling_names_file_symbol_and_version(self) -> None:
        data = _clean_library(verneed={"libc.so.6": ["GLIBC_2.43"]},
                              undefined=(("__future_helper", ("libc.so.6", "GLIBC_2.43")),))
        path = self.write("libfuture.so.1", data)
        code, out = self.gate(path)
        self.assertEqual(code, 1)
        self.assertIn("ceiling", out)
        self.assertIn("__future_helper", out)
        self.assertIn("GLIBC_2.43", out)
        self.assertIn("libfuture.so.1", out)

    def test_ceiling_comes_from_manifest_header(self) -> None:
        manifest = os.path.join(self.tmp, "baseline.manifest")
        digest = hashlib.sha256(b"x").hexdigest()
        with open(manifest, "w", encoding="ascii", newline="\n") as fh:
            fh.write("# pmon-sysroot-manifest: 1\n# glibc-baseline: 2.34\n# gcc-version: 15.2\n"
                     "# ubuntu-snapshot: 20261201T000000Z\n# ppa-snapshot: 20261201T000000Z\n"
                     "# top-level: libc6\n"
                     f"libc6 2.35-0 {digest} http://127.0.0.1:1/pool/libc6.deb\n")
        path = self.write("libclean.so.1", _clean_library())
        code, out = self.gate(path, extra=("--manifest", manifest))
        self.assertEqual(code, 1, out)
        self.assertIn("GLIBC_2.35", out)
        self.assertIn("glibc-baseline 2.34", out)

    def test_glibc_private_rejected(self) -> None:
        data = _clean_library(verneed={"libc.so.6": ["GLIBC_PRIVATE"]},
                              undefined=(("_dl_private", ("libc.so.6", "GLIBC_PRIVATE")),))
        code, out = self.gate(self.write("libprivate.so.1", data))
        self.assertEqual(code, 1)
        self.assertIn("GLIBC_PRIVATE", out)

    def test_patch_version_above_baseline_rejected(self) -> None:
        # GLIBC_2.35.1 is above the 2.35 baseline even though (major, minor) match.
        data = _clean_library(verneed={"libc.so.6": ["GLIBC_2.35.1"]},
                              undefined=(("late_symbol", ("libc.so.6", "GLIBC_2.35.1")),))
        code, out = self.gate(self.write("libpatch.so.1", data))
        self.assertEqual(code, 1, out)
        self.assertIn("GLIBC_2.35.1", out)

    def test_three_component_version_below_baseline_passes(self) -> None:
        # The default clean library already needs GLIBC_2.2.5 (a three-component version below the baseline).
        code, out = self.gate(self.write("libthree.so.1", _clean_library()))
        self.assertEqual(code, 0, out)

    def test_unrecognized_glibc_version_name_rejected(self) -> None:
        # -z pack-relative-relocs makes the link require GLIBC_ABI_DT_RELR, which glibc 2.35 does not provide.
        data = _clean_library(verneed={"libc.so.6": ["GLIBC_2.35", "GLIBC_ABI_DT_RELR"]},
                              undefined=(("__libc_start_main", ("libc.so.6", "GLIBC_ABI_DT_RELR")),))
        code, out = self.gate(self.write("librelr.so.1", data))
        self.assertEqual(code, 1, out)
        self.assertIn("GLIBC_ABI_DT_RELR", out)
        self.assertIn("unrecognized", out)

    def test_dynamic_elf_without_dynsym_rejected(self) -> None:
        # The dynamic symbol table is hidden (its section type changed), while DT_NEEDED and the version needs remain.
        data = bytearray(_clean_library(needed=("libc.so.6", "libstdc++.so.6"),
                                        verneed={"libc.so.6": ["GLIBC_2.43"]},
                                        undefined=(("qsort", ("libc.so.6", "GLIBC_2.43")),)))
        shoff, = struct.unpack_from("<Q", data, 40)
        shnum, = struct.unpack_from("<H", data, 60)
        hidden = 0
        for i in range(shnum):
            if struct.unpack_from("<I", data, shoff + i * 64 + 4)[0] == 11:  # SHT_DYNSYM
                struct.pack_into("<I", data, shoff + i * 64 + 4, 1)  # SHT_PROGBITS
                hidden += 1
        self.assertEqual(hidden, 1)
        code, out = self.gate(self.write("libnodynsym.so.1", bytes(data)))
        self.assertEqual(code, 1, out)
        self.assertIn("unsupported", out)
        self.assertIn("SHT_DYNSYM", out)

    def test_extended_section_numbering_is_read_not_skipped(self) -> None:
        # e_shnum is 0 and the real count sits in section header 0 (sh_size): the dependencies must still be checked.
        data = bytearray(_clean_library(needed=("libc.so.6", "libstdc++.so.6"),
                                        verneed={"libc.so.6": ["GLIBC_2.43"]},
                                        undefined=(("qsort", ("libc.so.6", "GLIBC_2.43")),)))
        shoff, = struct.unpack_from("<Q", data, 40)
        shnum, = struct.unpack_from("<H", data, 60)
        struct.pack_into("<H", data, 60, 0)
        struct.pack_into("<Q", data, shoff + 32, shnum)
        code, out = self.gate(self.write("libextended.so.1", bytes(data)))
        self.assertEqual(code, 1, out)
        self.assertIn("libstdc++", out)

    def test_extended_section_numbering_clean_library_passes(self) -> None:
        data = bytearray(_clean_library())
        shoff, = struct.unpack_from("<Q", data, 40)
        shnum, = struct.unpack_from("<H", data, 60)
        struct.pack_into("<H", data, 60, 0)
        struct.pack_into("<Q", data, shoff + 32, shnum)
        code, out = self.gate(self.write("libextended_ok.so.1", bytes(data)))
        self.assertEqual(code, 0, out)

    def test_extended_section_count_zero_rejected(self) -> None:
        data = bytearray(_clean_library())
        struct.pack_into("<H", data, 60, 0)
        code, out = self.gate(self.write("libextended_zero.so.1", bytes(data)))
        self.assertEqual(code, 1, out)
        self.assertIn("unsupported", out)

    def test_static_elf_without_dynamic_sections_still_passes(self) -> None:
        # No dynamic sections at all (a static executable): nothing to hide, nothing to reject.
        data = bytearray(_clean_library())
        shoff, = struct.unpack_from("<Q", data, 40)
        shnum, = struct.unpack_from("<H", data, 60)
        for i in range(shnum):
            sh_type = struct.unpack_from("<I", data, shoff + i * 64 + 4)[0]
            if sh_type in (6, 11, 0x6FFFFFFE, 0x6FFFFFFF):  # DYNAMIC, DYNSYM, VERNEED, VERSYM
                struct.pack_into("<I", data, shoff + i * 64 + 4, 1)
        code, out = self.gate(self.write("libstaticlike.so.1", bytes(data)))
        self.assertEqual(code, 0, out)

    def test_cxx_runtime_needed_rejected(self) -> None:
        for lib in ("libstdc++.so.6", "libgcc_s.so.1"):
            with self.subTest(lib=lib):
                data = _clean_library(needed=("libc.so.6", lib))
                code, out = self.gate(self.write(f"libneed-{lib}", data))
                self.assertEqual(code, 1)
                self.assertIn("cxx-runtime", out)
                self.assertIn(lib, out)

    def test_cxx_version_requirement_rejected(self) -> None:
        data = _clean_library(verneed={"libc.so.6": ["GLIBC_2.35"], "libstdc++.so.6": ["GLIBCXX_3.4.34"]},
                              undefined=(("_ZNSt6thread4joinEv", ("libstdc++.so.6", "GLIBCXX_3.4.34")),))
        code, out = self.gate(self.write("libcxxver.so.1", data))
        self.assertEqual(code, 1)
        self.assertIn("GLIBCXX_3.4.34", out)
        self.assertIn("cxx-runtime", out)

    def test_needed_outside_allowlist_rejected(self) -> None:
        data = _clean_library(needed=("libc.so.6", "libpng16.so.16"))
        code, out = self.gate(self.write("libpng-user.so.1", data))
        self.assertEqual(code, 1)
        self.assertIn("needed", out)
        self.assertIn("libpng16.so.16", out)

    def test_layer_tier_rejects_windowing_libs(self) -> None:
        # The layer may not need a windowing library even though an executable may (both checked by name).
        for lib in ("libwayland-client.so.0", "libxcb.so.1"):
            with self.subTest(lib=lib):
                data = build_elf(needed=("libc.so.6", lib), defined=CLEAN_LAYER_SYMBOLS)
                code, out = self.gate(self.write(LAYER, data, subdir=lib.replace(".", "_")))
                self.assertEqual(code, 1, out)
                self.assertIn("needed", out)
                self.assertIn(LAYER, out)
                self.assertIn(lib, out)
                self.assertIn("layer allowlist", out)

    def test_layer_checks_apply_to_a_symlink_alias_that_sorts_first(self) -> None:
        # Files are de-duplicated by real path and the first name wins: an alias sorting before the layer must not turn
        # the layer into an executable (wider allowlist, no export-surface check).
        symbols = CLEAN_LAYER_SYMBOLS + (("vkExtraEntry", "global", "default"),)
        data = build_elf(needed=("libc.so.6", "libwayland-client.so.0"), defined=symbols)
        real = self.write(LAYER, data, subdir="stage")
        os.symlink(real, os.path.join(os.path.dirname(real), "a-layer-alias.so"))
        code, out = self.gate(os.path.dirname(real))
        self.assertEqual(code, 1, out)
        self.assertIn("layer allowlist", out)
        self.assertIn("libwayland-client.so.0", out)
        self.assertIn("layer-surface", out)
        self.assertIn("vkExtraEntry", out)

    def test_executable_tier_allows_windowing_libs(self) -> None:
        data = build_elf(needed=("libc.so.6", "libwayland-client.so.0", "libxcb.so.1"),
                         defined=())
        code, out = self.gate(self.write("presentmon", data))
        self.assertEqual(code, 0, out)

    def test_executable_tier_rejects_libdecor(self) -> None:
        # libdecor is not part of the sysroot and no longer allowlisted: an executable that needs it fails the needed rule.
        data = build_elf(needed=("libc.so.6", "libdecor-0.so.0"), defined=())
        code, out = self.gate(self.write("presentmon", data))
        self.assertEqual(code, 1, out)
        self.assertIn("needed", out)
        self.assertIn("libdecor-0.so.0", out)
        self.assertIn("executable allowlist", out)

    def test_layer_surface_rejects_extra_global_export(self) -> None:
        symbols = CLEAN_LAYER_SYMBOLS + (("vkExtraEntry", "global", "default"),)
        clean = build_elf(needed=("libc.so.6",), defined=CLEAN_LAYER_SYMBOLS)
        extra = build_elf(needed=("libc.so.6",), defined=symbols)
        self.assertEqual(self.gate(self.write(LAYER, clean, "clean"))[0], 0)
        code, out = self.gate(self.write(LAYER, extra, "extra"))
        self.assertEqual(code, 1)
        self.assertIn("layer-surface", out)
        self.assertIn("vkExtraEntry", out)
        self.assertNotIn("vkGetInstanceProcAddr", out)

    def test_layer_surface_rejects_weak_export(self) -> None:
        data = build_elf(needed=("libc.so.6",), defined=CLEAN_LAYER_SYMBOLS + (("vkWeakEntry", "weak", "default"),))
        code, out = self.gate(self.write(LAYER, data))
        self.assertEqual(code, 1)
        self.assertIn("vkWeakEntry", out)

    def test_layer_surface_allows_hidden_and_local_symbols(self) -> None:
        data = build_elf(needed=("libc.so.6",), defined=CLEAN_LAYER_SYMBOLS + (
            ("hidden_helper", "global", "hidden"), ("local_helper", "local", "default")))
        code, out = self.gate(self.write(LAYER, data))
        self.assertEqual(code, 0, out)

    def test_layer_surface_only_applies_to_layer_basename(self) -> None:
        data = build_elf(needed=("libc.so.6",), defined=CLEAN_LAYER_SYMBOLS + (("vkExtraEntry", "global", "default"),))
        code, out = self.gate(self.write("libother.so.1", data))
        self.assertEqual(code, 0, out)

    def test_layer_surface_rejects_gnu_unique_export(self) -> None:
        # Static libstdc++ template statics are GNU-unique; they must not be skipped by the export rule.
        data = build_elf(needed=("libc.so.6",), defined=CLEAN_LAYER_SYMBOLS + (("_ZN3tpl6staticE", "unique", "default"),))
        code, out = self.gate(self.write(LAYER, data))
        self.assertEqual(code, 1, out)
        self.assertIn("layer-surface", out)
        self.assertIn("_ZN3tpl6staticE", out)

    def test_layer_surface_rejects_protected_export(self) -> None:
        data = build_elf(needed=("libc.so.6",), defined=CLEAN_LAYER_SYMBOLS + (("vkProtectedEntry", "global", "protected"),))
        code, out = self.gate(self.write(LAYER, data))
        self.assertEqual(code, 1, out)
        self.assertIn("layer-surface", out)
        self.assertIn("vkProtectedEntry", out)

    def test_layer_surface_allows_listed_protected_export(self) -> None:
        # A name on the export list passes whatever its visibility; only unlisted names are violations.
        listed = (("vkNegotiateLoaderLayerInterfaceVersion", "global", "protected"),) + CLEAN_LAYER_SYMBOLS[1:]
        data = build_elf(needed=("libc.so.6",), defined=listed)
        code, out = self.gate(self.write(LAYER, data))
        self.assertEqual(code, 0, out)

    def test_all_violations_reported_before_exit(self) -> None:
        data = build_elf(needed=("libstdc++.so.6", "libpng16.so.16"),
                         verneed={"libc.so.6": ["GLIBC_2.43", "GLIBC_PRIVATE"]},
                         undefined=(("f_new", ("libc.so.6", "GLIBC_2.43")),
                                    ("g_priv", ("libc.so.6", "GLIBC_PRIVATE"))))
        code, out = self.gate(self.write("libmany.so.1", data))
        self.assertEqual(code, 1)
        fails = [line for line in out.splitlines() if line.startswith("FAIL ")]
        self.assertGreaterEqual(len(fails), 4, out)
        self.assertIn("libstdc++.so.6", out)
        self.assertIn("libpng16.so.16", out)
        self.assertIn("GLIBC_2.43", out)
        self.assertIn("GLIBC_PRIVATE", out)

    def test_directory_scan_finds_elf(self) -> None:
        scanned = os.path.join(self.tmp, "stage")
        self.write("libok.so.1", _clean_library(), subdir="stage")
        self.write("notes.txt", b"GLIBC_2.43 mentioned in text only\n", subdir="stage")
        self.write("libbad.so.1", _clean_library(verneed={"libc.so.6": ["GLIBC_2.43"]},
                                                 undefined=(("late", ("libc.so.6", "GLIBC_2.43")),)),
                   subdir="stage/nested")
        code, out = self.gate(scanned)
        self.assertEqual(code, 0, out)
        self.assertIn("OK 1 files", out)
        code, out = self.gate(scanned, recursive=True)
        self.assertEqual(code, 1)
        self.assertIn("libbad.so.1", out)

    def test_non_elf_files_ignored(self) -> None:
        path = self.write("readme.txt", b"needs GLIBC_2.43 and libstdc++.so.6 in prose\n")
        code, out = self.gate(path)
        self.assertEqual(code, 0, out)
        self.assertIn("OK 0 files", out)

    def test_relocatable_objects_ignored(self) -> None:
        data = build_elf(needed=("libstdc++.so.6",), etype=ET_REL)
        code, out = self.gate(self.write("object.o", data))
        self.assertEqual(code, 0, out)
        self.assertIn("OK 0 files", out)

    def test_unsupported_elf_reported(self) -> None:
        data = build_elf(needed=("libc.so.6",), elfclass=1)
        code, out = self.gate(self.write("lib32.so", data))
        self.assertEqual(code, 1)
        self.assertIn("unsupported", out)

    def test_missing_path_is_an_error(self) -> None:
        with self.assertRaises(SystemExit):
            self.gate(os.path.join(self.tmp, "absent"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
