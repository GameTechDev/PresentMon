#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Hermetic tests for scripts/portable/sysroot.py: acquisition, normalization, caching and failure handling.

Each test serves tiny synthetic .deb files from a local HTTP server, so no network and no real sysroot are needed.
The manifest uses http://127.0.0.1 URLs, which the manifest parser accepts for tests only.
"""

from __future__ import annotations

import contextlib
import hashlib
import http.client
import io
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest import mock

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PORTABLE_DIR = os.path.normpath(os.path.join(TESTS_DIR, "..", "scripts", "portable"))
SYSROOT_PY = os.path.join(PORTABLE_DIR, "sysroot.py")
sys.path.insert(0, PORTABLE_DIR)

import sysroot  # noqa: E402
import sysroot_manifest  # noqa: E402

GLIBC_VERSION = "2.35-0test1"
LIBSTDCXX_VERSION = "15.2.0-test"
EXTRA_VERSION = "1.0-test"


def _pool_path(name: str, version: str) -> str:
    """URL path of one fixture .deb on the local archive server."""
    return f"/pool/{name}_{version}_amd64.deb"


def _ar_archive(members: list[tuple[str, bytes]]) -> bytes:
    """Build a GNU-format ar archive (the .deb container) from (name, data) members."""
    out = bytearray(b"!<arch>\n")
    for name, data in members:
        out += f"{name:<16}{0:<12}{0:<6}{0:<6}{'100644':<8}{len(data):<10}".encode("ascii") + b"`\n"
        out += data
        if len(data) % 2:
            out += b"\n"
    return bytes(out)


def _tar_gz(entries: list[tuple[str, object]]) -> bytes:
    """Build a gzip-compressed tar. A tuple payload is a symlink ("link", target); bytes are regular files."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tf:
        for name, payload in entries:
            info = tarfile.TarInfo(name)
            if isinstance(payload, tuple):
                info.type = tarfile.SYMTYPE
                info.linkname = payload[1]
                tf.addfile(info)
            else:
                info.size = len(payload)
                info.mode = 0o644
                tf.addfile(info, io.BytesIO(payload))
    return buf.getvalue()


def make_deb(entries: list[tuple[str, object]]) -> bytes:
    """A .deb with a debian-binary, an empty control member, and a data.tar.gz holding entries."""
    return _ar_archive([
        ("debian-binary", b"2.0\n"),
        ("control.tar.gz", _tar_gz([])),
        ("data.tar.gz", _tar_gz(entries)),
    ])


GLIBC_ENTRIES: list[tuple[str, object]] = [
    ("./usr/include/features.h", b"#define __GLIBC__ 2\n#define __GLIBC_MINOR__ 35\n"),
    ("./usr/lib/x86_64-linux-gnu/libc.so.6", b"fake-libc\n"),
    ("./usr/lib/x86_64-linux-gnu/libc.so",
     b"/* GNU ld script */\nGROUP ( /usr/lib/x86_64-linux-gnu/libc.so.6 /usr/lib/x86_64-linux-gnu/libc_nonshared.a )\n"),
    ("./usr/lib/x86_64-linux-gnu/libabs.so.1", ("link", "/usr/lib/x86_64-linux-gnu/libc.so.6")),
    ("./usr/lib/x86_64-linux-gnu/libc_nonshared.a", b"fake-libc-nonshared\n"),
    ("./usr/lib/x86_64-linux-gnu/libm.so.6", b"fake-libm\n"),
    ("./usr/lib/x86_64-linux-gnu/libm.so",
     b"/* GNU ld script */\nOUTPUT_FORMAT(elf64-x86-64)\nGROUP ( /usr/lib/x86_64-linux-gnu/libm.so.6 )\n"),
    ("./usr/lib/x86_64-linux-gnu/libm-2.35.a", b"fake-libm-static\n"),
    ("./usr/lib/x86_64-linux-gnu/libmvec.a", b"fake-libmvec-static\n"),
    ("./usr/lib/x86_64-linux-gnu/libm.a",
     b"/* GNU ld script and/or comment */\nGROUP ( /usr/lib/x86_64-linux-gnu/libm-2.35.a /usr/lib/x86_64-linux-gnu/libmvec.a )\n"),
    ("./usr/lib/x86_64-linux-gnu/pkgconfig/fake.pc", b"prefix=/usr\nlibdir=${prefix}/lib/x86_64-linux-gnu\n"),
    ("./usr/share/doc/fake-glibc/README", b"dropped by normalization\n"),
]
LIBSTDCXX_ENTRIES: list[tuple[str, object]] = [
    ("./usr/include/c++/15/bits/c++config.h", b"#define _GLIBCXX_RELEASE 15\n"),
    ("./usr/lib/gcc/x86_64-linux-gnu/15/libstdc++.a", b"fake-libstdcxx-static\n"),
    ("./usr/lib/gcc/x86_64-linux-gnu/15/libgcc.a", b"fake-libgcc-static\n"),
    ("./usr/lib/gcc/x86_64-linux-gnu/15/libgcc_eh.a", b"fake-libgcc-eh-static\n"),
]
EXTRA_ENTRIES: list[tuple[str, object]] = [
    # Lives under the top-level lib directory so normalization exercises the merged-usr move and recursive merge.
    ("./lib/x86_64-linux-gnu/libextra.so.1", b"extra\n"),
]
OVERLAY_NAME = "fake-hdrs"
OVERLAY_VERSION = "6.8-test"
OVERLAY_SRC = "usr/src/fake-hdrs/include/uapi/drm/xe_drm.h"
OVERLAY_DEST = "usr/include/drm/xe_drm.h"
OVERLAY_LINE = f"# overlay: {OVERLAY_NAME} {OVERLAY_SRC} {OVERLAY_DEST}"
OVERLAY_ENTRIES: list[tuple[str, object]] = [
    ("./usr/src/fake-hdrs/include/uapi/drm/xe_drm.h", b"struct drm_xe_mem_region { int id; };\n"),
    ("./usr/src/fake-hdrs/include/uapi/drm/other.h", b"#define OTHER_HEADER 1\n"),
    ("./usr/share/fake-hdrs/unrelated", b"not listed in the manifest\n"),
]
COLLIDING_ENTRIES: list[tuple[str, object]] = [
    ("./usr/include/drm/xe_drm.h", b"regular package header\n"),
]
HEADER_LINES = 6  # number of header lines written by _manifest_text before any extra header


def _packages() -> list[tuple[str, str, bytes]]:
    """Fixture packages in manifest order: (name, version, deb bytes)."""
    return [
        ("fake-extra", EXTRA_VERSION, make_deb(EXTRA_ENTRIES)),
        ("fake-glibc", GLIBC_VERSION, make_deb(GLIBC_ENTRIES)),
        ("fake-libstdcxx", LIBSTDCXX_VERSION, make_deb(LIBSTDCXX_ENTRIES)),
    ]


def _manifest_text(port: int, packages: list[tuple[str, str, bytes]], extra_header: str = "") -> str:
    """Render a version-1 manifest pointing at the local archive server."""
    lines = [
        "# pmon-sysroot-manifest: 1",
        "# glibc-baseline: 2.35",
        "# gcc-version: 15.2",
        "# ubuntu-snapshot: 20261201T000000Z",
        "# ppa-snapshot: 20261201T000000Z",
        "# top-level: fake-glibc",
    ]
    if extra_header:
        lines.append(f"# {extra_header}")
    for name, version, deb in packages:
        sha = hashlib.sha256(deb).hexdigest()
        lines.append(f"{name} {version} {sha} http://127.0.0.1:{port}{_pool_path(name, version)}")
    return "\n".join(lines) + "\n"


def _sha256(path: str) -> str:
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def _tree_listing(root: str) -> list[tuple[str, str, str]]:
    """Sorted (kind, relative path, detail) listing: symlink target, file digest, or directory marker."""
    entries: list[tuple[str, str, str]] = []
    for dp, dns, fns in os.walk(root):
        for name in dns + fns:
            p = os.path.join(dp, name)
            rel = os.path.relpath(p, root)
            if os.path.islink(p):
                entries.append(("link", rel, os.readlink(p)))
            elif os.path.isdir(p):
                entries.append(("dir", rel, ""))
            else:
                entries.append(("file", rel, _sha256(p)))
    return sorted(entries)


class _Archive:
    """Shared state between the test and the archive server handler threads."""

    def __init__(self, files: dict[str, bytes]) -> None:
        self.files = files
        self.counts: dict[str, int] = {}
        self.corrupt: set[str] = set()
        self.blocked: dict[str, threading.Event] = {}
        self.truncate: dict[str, int] = {}
        self.delay = 0.0
        self.lock = threading.Lock()
        self._seen: dict[str, threading.Event] = {}

    def seen_event(self, path: str) -> threading.Event:
        """Event set when the first request for path arrives."""
        with self.lock:
            return self._seen.setdefault(path, threading.Event())


class _Handler(BaseHTTPRequestHandler):
    """Serves fixture packages, counting requests and applying per-test behaviors."""

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002 (BaseHTTPRequestHandler signature)
        return

    def do_GET(self) -> None:  # noqa: N802 (BaseHTTPRequestHandler naming)
        archive: _Archive = self.server.archive  # type: ignore[attr-defined]
        path = self.path.split("?", 1)[0]
        with archive.lock:
            archive.counts[path] = archive.counts.get(path, 0) + 1
            gate = archive.blocked.get(path)
            corrupt = path in archive.corrupt
            cut = archive.truncate.get(path, 0) > 0
            if cut:
                archive.truncate[path] -= 1
            delay = archive.delay
        archive.seen_event(path).set()
        if delay:
            time.sleep(delay)
        if gate is not None:
            gate.wait(timeout=60)
        body = archive.files.get(path)
        if body is None:
            self.send_error(404)
            return
        if corrupt:
            body = body[:-1] + bytes([body[-1] ^ 0xFF])
        try:
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Content-Type", "application/octet-stream")
            self.end_headers()
            # A truncated response announces the full length, sends half of it, and closes the connection.
            self.wfile.write(body[: len(body) // 2] if cut else body)
            self.close_connection = True
        except (BrokenPipeError, ConnectionResetError):
            pass


class _Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


class SysrootAcquireTest(unittest.TestCase):
    """Each test gets a fresh temp directory, archive server, manifest, and cache."""

    def setUp(self) -> None:
        self.tmp = tempfile.mkdtemp(prefix="pmon-sysroot-test-")
        self.packages = _packages()
        files = {_pool_path(name, version): deb for name, version, deb in self.packages}
        self.archive = _Archive(files)
        self.server = _Server(("127.0.0.1", 0), _Handler)
        self.server.archive = self.archive  # type: ignore[attr-defined]
        self.port = self.server.server_address[1]
        self.server_thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.server_thread.start()
        self.server_up = True
        self.manifest = os.path.join(self.tmp, "sysroot.manifest")
        self.write_manifest(self.manifest, _manifest_text(self.port, self.packages))
        self.cache = os.path.join(self.tmp, "cache")

    def tearDown(self) -> None:
        for gate in self.archive.blocked.values():
            gate.set()
        self.stop_server()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def stop_server(self) -> None:
        if self.server_up:
            self.server.shutdown()
            self.server.server_close()
            self.server_up = False

    @staticmethod
    def write_manifest(path: str, text: str) -> None:
        with open(path, "w", encoding="ascii", newline="\n") as fh:
            fh.write(text)

    @staticmethod
    def sysroot_env(cache: str | None = None, path: str | None = None) -> dict[str, str]:
        env = {k: v for k, v in os.environ.items() if k != "PMON_SYSROOT_CACHE_DIR"}
        if path is not None:
            env["PATH"] = path
        if cache is not None:
            env["PMON_SYSROOT_CACHE_DIR"] = cache
        return env

    def run_sysroot(self, *args: str, cwd: str | None = None, cache: str | None = None, path: str | None = None,
                    env_extra: dict[str, str] | None = None) -> subprocess.CompletedProcess:
        env = self.sysroot_env(cache, path)
        if env_extra:
            env.update(env_extra)
        return subprocess.run([sys.executable, SYSROOT_PY, *args], cwd=cwd or self.tmp, env=env,
                              capture_output=True, text=True, timeout=120, check=False)

    def ensure(self, cache: str | None = None, **kwargs: object) -> subprocess.CompletedProcess:
        return self.run_sysroot("ensure", "--manifest", self.manifest, cache=cache or self.cache, **kwargs)

    def digest(self) -> str:
        return sysroot_manifest.load(self.manifest).digest

    def key(self) -> str:
        return sysroot.sysroot_key(sysroot_manifest.load(self.manifest))

    def staging_debris(self, cache: str) -> list[str]:
        return [n for n in os.listdir(cache) if n.startswith(".staging-")]

    def test_ensure_publishes_normalized_tree(self) -> None:
        result = self.ensure()
        self.assertEqual(result.returncode, 0, result.stderr)
        root = result.stdout.strip()
        self.assertEqual(root, os.path.join(self.cache, self.key(), "root"))
        self.assertEqual(sysroot.glibc_version(root), "2.35")
        self.assertEqual(sysroot.gcc_release(root), "15")
        self.assertEqual(os.readlink(os.path.join(root, "usr/lib/x86_64-linux-gnu/libabs.so.1")), "libc.so.6")
        self.assertEqual(os.readlink(os.path.join(root, "lib")), "usr/lib")
        self.assertTrue(os.path.isfile(os.path.join(root, "usr/lib/x86_64-linux-gnu/libextra.so.1")))
        with open(os.path.join(root, "usr/lib/x86_64-linux-gnu/libc.so"), encoding="ascii") as fh:
            script = fh.read()
        self.assertIn("libc.so.6", script)
        self.assertNotIn("/usr/lib", script)
        with open(os.path.join(root, "usr/lib/x86_64-linux-gnu/pkgconfig/fake.pc"), encoding="ascii") as fh:
            self.assertIn("prefix=${pcfiledir}/../../..", fh.read())
        self.assertFalse(os.path.exists(os.path.join(root, "usr/share/doc")))
        self.assertEqual(sysroot.check(root), [])
        with open(os.path.join(self.cache, self.key(), "VALID"), encoding="ascii") as fh:
            self.assertEqual(fh.readline().strip(), self.key())
        self.assertEqual(self.staging_debris(self.cache), [])

    def test_path_and_info_subcommands(self) -> None:
        missing = self.run_sysroot("path", "--manifest", self.manifest, cache=self.cache)
        self.assertEqual(missing.returncode, 1)
        self.assertEqual(self.ensure().returncode, 0)
        path = self.run_sysroot("path", "--manifest", self.manifest, cache=self.cache)
        self.assertEqual(path.returncode, 0, path.stderr)
        self.assertEqual(path.stdout.strip(), os.path.join(self.cache, self.key(), "root"))
        info = self.run_sysroot("info", "glibc-baseline", "--manifest", self.manifest)
        self.assertEqual(info.stdout.strip(), "2.35")
        digest = self.run_sysroot("info", "digest", "--manifest", self.manifest)
        self.assertEqual(digest.stdout.strip(), self.digest())

    def test_acquisition_requires_link_inputs(self) -> None:
        # A glibc package without libc.so: acquisition must fail naming the missing link input, never publish.
        glibc_deb = make_deb([entry for entry in GLIBC_ENTRIES if entry[0] != "./usr/lib/x86_64-linux-gnu/libc.so"])
        packages = [(name, version, glibc_deb if name == "fake-glibc" else deb)
                    for name, version, deb in self.packages]
        self.archive.files[_pool_path("fake-glibc", GLIBC_VERSION)] = glibc_deb
        self.write_manifest(self.manifest, _manifest_text(self.port, packages))
        result = self.ensure()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("usr/lib/x86_64-linux-gnu/libc.so", result.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.cache, self.key())))
        self.assertEqual(self.staging_debris(self.cache), [])

    def test_key_subcommand_and_digest_contract(self) -> None:
        key = self.run_sysroot("key", "--manifest", self.manifest)
        self.assertEqual(key.returncode, 0, key.stderr)
        self.assertEqual(key.stdout.strip(), self.key())
        digest = self.run_sysroot("info", "digest", "--manifest", self.manifest)
        self.assertEqual(digest.stdout.strip(), self.digest())
        with open(self.manifest, "rb") as fh:
            self.assertEqual(digest.stdout.strip(), hashlib.sha256(fh.read()).hexdigest())
        self.assertNotEqual(key.stdout.strip(), self.digest())

    def test_format_version_bump_selects_new_entry(self) -> None:
        first = self.ensure()
        self.assertEqual(first.returncode, 0, first.stderr)
        first_key = self.key()
        first_valid = os.path.join(self.cache, first_key, "VALID")
        with open(first_valid, "rb") as fh:
            first_valid_bytes = fh.read()
        counts_before = dict(self.archive.counts)
        # The in-process call reads FORMAT_VERSION at call time, so patching the module constant selects a new key.
        out = io.StringIO()
        with mock.patch.object(sysroot, "FORMAT_VERSION", 99):
            bumped_key = sysroot.sysroot_key(sysroot_manifest.load(self.manifest))
            with contextlib.redirect_stdout(out):
                rc = sysroot.main(["ensure", "--manifest", self.manifest, "--cache-dir", self.cache])
        self.assertEqual(rc, 0)
        self.assertNotEqual(bumped_key, first_key)
        self.assertEqual(out.getvalue().strip(), os.path.join(self.cache, bumped_key, "root"))
        self.assertTrue(os.path.isfile(os.path.join(self.cache, bumped_key, "VALID")))
        with open(first_valid, "rb") as fh:
            self.assertEqual(fh.read(), first_valid_bytes)
        for path, count in counts_before.items():
            self.assertEqual(self.archive.counts.get(path, 0), 2 * count, path)

    def test_valid_marker_records_key_and_format(self) -> None:
        self.assertEqual(self.ensure().returncode, 0)
        with open(os.path.join(self.cache, self.key(), "VALID"), encoding="ascii") as fh:
            lines = fh.read().splitlines()
        self.assertEqual(lines[0], self.key())
        self.assertIn(f"format: {sysroot.FORMAT_VERSION}", lines)
        self.assertIn(f"manifest-sha256: {self.digest()}", lines)

    def test_identical_trees(self) -> None:
        roots = []
        for name in ("cache-a", "cache-b"):
            result = self.ensure(cache=os.path.join(self.tmp, name))
            self.assertEqual(result.returncode, 0, result.stderr)
            roots.append(result.stdout.strip())
        listing_a = _tree_listing(roots[0])
        self.assertGreater(len(listing_a), 5)
        self.assertEqual(listing_a, _tree_listing(roots[1]))

    def test_manifest_change_new_entry(self) -> None:
        first = self.ensure()
        self.assertEqual(first.returncode, 0, first.stderr)
        first_digest = self.digest()
        first_key = self.key()
        first_valid = os.path.join(self.cache, first_key, "VALID")
        with open(first_valid, "rb") as fh:
            first_valid_bytes = fh.read()
        first_mtime = os.path.getmtime(first_valid)

        variant = os.path.join(self.tmp, "sysroot-variant.manifest")
        self.write_manifest(variant, _manifest_text(self.port, self.packages, extra_header="fixture-variant: b"))
        second = self.run_sysroot("ensure", "--manifest", variant, cache=self.cache)
        self.assertEqual(second.returncode, 0, second.stderr)
        second_digest = sysroot_manifest.load(variant).digest
        self.assertNotEqual(first_digest, second_digest)
        second_key = sysroot.sysroot_key(sysroot_manifest.load(variant))
        self.assertEqual(second.stdout.strip(), os.path.join(self.cache, second_key, "root"))
        self.assertTrue(os.path.isfile(os.path.join(self.cache, second_key, "VALID")))
        with open(first_valid, "rb") as fh:
            self.assertEqual(fh.read(), first_valid_bytes)
        self.assertEqual(os.path.getmtime(first_valid), first_mtime)

    def test_reuse_without_network(self) -> None:
        first = self.ensure()
        self.assertEqual(first.returncode, 0, first.stderr)
        self.stop_server()
        elsewhere = os.path.join(self.tmp, "elsewhere")
        os.makedirs(elsewhere)
        again = self.ensure(cwd=elsewhere)
        self.assertEqual(again.returncode, 0, again.stderr)
        self.assertEqual(again.stdout.strip(), first.stdout.strip())
        self.assertEqual(again.stdout.strip(), os.path.join(self.cache, self.key(), "root"))

    def test_cache_dir_override(self) -> None:
        home = os.path.join(self.tmp, "home")
        os.makedirs(home)
        custom = os.path.join(self.tmp, "custom-cache")
        env_extra = {"HOME": home, "XDG_CACHE_HOME": os.path.join(home, ".cache")}
        result = self.run_sysroot("ensure", "--manifest", self.manifest, "--cache-dir", custom, env_extra=env_extra)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(result.stdout.startswith(custom + os.sep))
        self.assertTrue(os.path.isfile(os.path.join(custom, self.key(), "VALID")))
        self.assertFalse(os.path.exists(os.path.join(home, ".cache")))

    def test_digest_mismatch(self) -> None:
        self.archive.corrupt.add(_pool_path("fake-glibc", GLIBC_VERSION))
        result = self.ensure()
        self.assertEqual(result.returncode, 1)
        self.assertIn("fake-glibc", result.stderr)
        self.assertIn("sha256 mismatch", result.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.cache, self.key())))
        self.assertEqual(self.staging_debris(self.cache), [])

    def test_permanent_http_error_is_not_retried(self) -> None:
        # A 404 must fail on the first request; retrying would sleep through the whole backoff (155 s) first.
        missing = _pool_path("fake-glibc", GLIBC_VERSION)
        del self.archive.files[missing]
        result = self.ensure()
        self.assertEqual(result.returncode, 1)
        self.assertIn("fake-glibc", result.stderr)
        self.assertIn("404", result.stderr)
        self.assertEqual(self.archive.counts[missing], 1)
        self.assertNotIn("retrying", result.stderr)

    def test_truncated_download_is_retried(self) -> None:
        pool = _pool_path("fake-glibc", GLIBC_VERSION)
        self.archive.truncate[pool] = 2
        package = next(p for p in sysroot_manifest.load(self.manifest).packages if p.name == "fake-glibc")
        dest = os.path.join(self.tmp, "fake-glibc.deb")
        with mock.patch.object(sysroot.time, "sleep") as sleep:
            sysroot._download(package, dest)
        self.assertEqual(self.archive.counts[pool], 3)
        self.assertEqual(sleep.call_count, 2)
        with open(dest, "rb") as fh:
            self.assertEqual(hashlib.sha256(fh.read()).hexdigest(), package.sha256)

    def test_incomplete_read_is_retried_not_a_traceback(self) -> None:
        package = next(p for p in sysroot_manifest.load(self.manifest).packages if p.name == "fake-glibc")
        dest = os.path.join(self.tmp, "fake-glibc.deb")
        failure = http.client.IncompleteRead(b"partial", 10)
        with mock.patch.object(sysroot.time, "sleep"), \
                mock.patch.object(sysroot.urllib.request, "urlopen", side_effect=failure) as urlopen:
            with self.assertRaises(sysroot.SysrootError) as ctx:
                sysroot._download(package, dest)
        self.assertEqual(urlopen.call_count, sysroot.DOWNLOAD_ATTEMPTS)
        self.assertIn("fake-glibc", str(ctx.exception))

    def test_missing_extractor(self) -> None:
        empty = os.path.join(self.tmp, "empty-bin")
        os.makedirs(empty)
        result = self.ensure(path=empty)
        self.assertEqual(result.returncode, 1)
        self.assertIn("dpkg-deb", result.stderr)
        self.assertEqual(self.archive.counts, {})
        self.assertEqual(self.staging_debris(self.cache), [])

    def test_ar_tar_fallback(self) -> None:
        farm = os.path.join(self.tmp, "farm")
        os.makedirs(farm)
        for tool in ("ar", "tar", "gzip"):
            target = shutil.which(tool)
            if target is None:
                self.skipTest(f"{tool} not available on this host")
            os.symlink(target, os.path.join(farm, tool))
        self.assertIsNone(shutil.which("dpkg-deb", path=farm))
        result = self.ensure(path=farm)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(sysroot.glibc_version(result.stdout.strip()), "2.35")

    def test_check_flags_escapes(self) -> None:
        root = os.path.join(self.tmp, "tree")
        os.makedirs(os.path.join(root, "usr", "lib"))
        with open(os.path.join(root, "usr/lib/libok.so.1"), "w", encoding="ascii") as fh:
            fh.write("ok\n")
        os.symlink("libok.so.1", os.path.join(root, "usr/lib/libinside.so"))
        os.symlink("/etc/passwd", os.path.join(root, "usr/lib/abs-link"))
        os.symlink("../../../../../../etc/passwd", os.path.join(root, "usr/lib/esc-link"))
        violations = sysroot.check(root)
        self.assertTrue(any("abs-link: absolute symlink" in v for v in violations), violations)
        self.assertTrue(any("esc-link: symlink escapes sysroot" in v for v in violations), violations)
        self.assertFalse(any("libinside.so" in v or "libok.so.1" in v for v in violations), violations)
        result = self.run_sysroot("check", root)
        self.assertEqual(result.returncode, 1)

    def test_check_flags_escape_through_a_directory_symlink(self) -> None:
        # usr/lib/up -> ../.. is the root itself; usr/lib/libescape.so -> up/../host.so really leaves the sysroot even
        # though normpath of the link target would stay inside.
        root = os.path.join(self.tmp, "tree")
        os.makedirs(os.path.join(root, "usr", "lib"))
        with open(os.path.join(self.tmp, "host.so"), "w", encoding="ascii") as fh:
            fh.write("host\n")
        os.symlink("../..", os.path.join(root, "usr/lib/up"))
        os.symlink("up/../host.so", os.path.join(root, "usr/lib/libescape.so"))
        violations = sysroot.check(root)
        self.assertTrue(any("libescape.so: symlink escapes sysroot" in v for v in violations), violations)
        self.assertFalse(any(v.startswith("usr/lib/up:") for v in violations), violations)

    def test_check_flags_pkg_config_paths_that_resolve_outside(self) -> None:
        root = os.path.join(self.tmp, "tree")
        pc_dir = os.path.join(root, "usr", "lib", "x86_64-linux-gnu", "pkgconfig")
        os.makedirs(pc_dir)
        os.makedirs(os.path.join(root, "usr", "include"))
        with open(os.path.join(pc_dir, "escape.pc"), "w", encoding="ascii") as fh:
            fh.write("prefix=${pcfiledir}/../../../../../host\nincludedir=${prefix}/include\nName: escape\n")
        with open(os.path.join(pc_dir, "inside.pc"), "w", encoding="ascii") as fh:
            fh.write("prefix=${pcfiledir}/../../..\nincludedir=${prefix}/include\nlibdir=${prefix}/lib\n"
                     "Version=1.2.3\nName: inside\nCflags: -I${includedir}\n")
        violations = sysroot.check(root)
        self.assertTrue(any("escape.pc: pkg-config prefix resolves outside the sysroot" in v for v in violations),
                        violations)
        self.assertTrue(any("escape.pc: pkg-config includedir resolves outside the sysroot" in v for v in violations),
                        violations)
        self.assertFalse(any("inside.pc" in v for v in violations), violations)

    def test_check_rejects_missing_and_non_directory_roots(self) -> None:
        missing = os.path.join(self.tmp, "no-such-root")
        regular = os.path.join(self.tmp, "regular-file")
        with open(regular, "w", encoding="ascii") as fh:
            fh.write("x\n")
        for root in (missing, regular):
            self.assertTrue(any("not a directory" in v for v in sysroot.check(root)), root)
            proc = subprocess.run([sys.executable, SYSROOT_PY, "check", root], capture_output=True, text=True)
            self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
            self.assertNotIn("self-contained", proc.stdout)

    def test_concurrent_single_download(self) -> None:
        self.archive.delay = 0.3
        procs = [
            subprocess.Popen([sys.executable, SYSROOT_PY, "ensure", "--manifest", self.manifest], cwd=self.tmp,
                             env=self.sysroot_env(self.cache), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             text=True)
            for _ in range(2)
        ]
        outputs = [p.communicate(timeout=120) for p in procs]
        for proc, (_out, err) in zip(procs, outputs):
            self.assertEqual(proc.returncode, 0, err)
        self.assertEqual(len({out.strip() for out, _err in outputs}), 1)
        for name, version, _deb in self.packages:
            self.assertEqual(self.archive.counts.get(_pool_path(name, version)), 1, name)

    def test_interrupted_acquisition(self) -> None:
        blocked = _pool_path("fake-libstdcxx", LIBSTDCXX_VERSION)
        gate = threading.Event()
        self.archive.blocked[blocked] = gate
        proc = subprocess.Popen([sys.executable, SYSROOT_PY, "ensure", "--manifest", self.manifest], cwd=self.tmp,
                                env=self.sysroot_env(self.cache), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True)
        try:
            self.assertTrue(self.archive.seen_event(blocked).wait(60), "download never reached the blocked package")
            proc.kill()
            proc.communicate(timeout=30)
        finally:
            gate.set()
        self.assertFalse(os.path.exists(os.path.join(self.cache, self.key(), "VALID")))
        self.assertEqual(len(self.staging_debris(self.cache)), 1)

        del self.archive.blocked[blocked]
        result = self.ensure()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.staging_debris(self.cache), [])
        root = result.stdout.strip()
        self.assertEqual(sysroot.glibc_version(root), "2.35")
        self.assertTrue(os.path.isfile(os.path.join(root, "usr/include/c++/15/bits/c++config.h")))
        self.assertTrue(os.path.isfile(os.path.join(self.cache, self.key(), "VALID")))


    # Overlay tests: only the listed file of an overlay package reaches the sysroot.

    def use_overlay(self, overlay_line: str = OVERLAY_LINE, extra_packages: list[tuple[str, str, bytes]] = ()) -> None:
        """Add the overlay package (and any extra regular packages) to the archive and rewrite the manifest."""
        packages = list(self.packages) + [(OVERLAY_NAME, OVERLAY_VERSION, make_deb(OVERLAY_ENTRIES))]
        packages += list(extra_packages)
        for name, version, deb in packages:
            self.archive.files[_pool_path(name, version)] = deb
        self.packages = packages
        self.write_manifest(self.manifest, self.manifest_with(overlay_line, packages))

    def manifest_with(self, overlay_line: str, packages: list[tuple[str, str, bytes]]) -> str:
        """Manifest text with one overlay header line inserted after the top-level header."""
        lines = _manifest_text(self.port, packages).splitlines()
        return "\n".join(lines[:HEADER_LINES] + [overlay_line] + lines[HEADER_LINES:]) + "\n"

    def tool_farm(self, tools: tuple[str, ...]) -> str:
        """A PATH directory holding only the named tools (symlinks), so dpkg-deb is absent."""
        farm = os.path.join(self.tmp, "farm")
        os.makedirs(farm, exist_ok=True)
        for tool in tools:
            target = shutil.which(tool)
            if target is None:
                self.skipTest(f"{tool} not available on this host")
            os.symlink(target, os.path.join(farm, tool))
        return farm

    def test_overlay_extracts_only_listed_file(self) -> None:
        self.use_overlay()
        result = self.ensure()
        self.assertEqual(result.returncode, 0, result.stderr)
        root = result.stdout.strip()
        with open(os.path.join(root, OVERLAY_DEST), "rb") as fh:
            self.assertEqual(fh.read(), OVERLAY_ENTRIES[0][1])
        self.assertFalse(os.path.exists(os.path.join(root, "usr/include/drm/other.h")))
        self.assertFalse(os.path.exists(os.path.join(root, "usr/src")))
        self.assertFalse(os.path.exists(os.path.join(root, "usr/share/fake-hdrs")))
        self.assertEqual(sysroot.check(root), [])
        self.assertEqual(sysroot.glibc_version(root), "2.35")

    def test_overlay_destination_collision_fails(self) -> None:
        self.use_overlay(extra_packages=[("fake-collide", "1.0-test", make_deb(COLLIDING_ENTRIES))])
        result = self.ensure()
        self.assertEqual(result.returncode, 1)
        self.assertIn(OVERLAY_NAME, result.stderr)
        self.assertIn(OVERLAY_DEST, result.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.cache, self.key(), "VALID")))
        self.assertFalse(os.path.exists(os.path.join(self.cache, self.key())))
        self.assertEqual(self.staging_debris(self.cache), [])

    def test_overlay_missing_member_fails(self) -> None:
        missing = OVERLAY_LINE.replace("xe_drm.h", "absent.h")
        self.use_overlay(overlay_line=missing)
        result = self.ensure()
        self.assertEqual(result.returncode, 1)
        self.assertIn(OVERLAY_NAME, result.stderr)
        self.assertIn("absent.h", result.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.cache, self.key())))
        self.assertEqual(self.staging_debris(self.cache), [])

    def test_overlay_ar_tar_fallback(self) -> None:
        self.use_overlay()
        farm = self.tool_farm(("ar", "tar", "gzip"))
        self.assertIsNone(shutil.which("dpkg-deb", path=farm))
        result = self.ensure(path=farm)
        self.assertEqual(result.returncode, 0, result.stderr)
        root = result.stdout.strip()
        with open(os.path.join(root, OVERLAY_DEST), "rb") as fh:
            self.assertEqual(fh.read(), OVERLAY_ENTRIES[0][1])
        self.assertFalse(os.path.exists(os.path.join(root, "usr/src")))

    def test_overlay_manifest_rejected(self) -> None:
        packages = list(self.packages) + [(OVERLAY_NAME, OVERLAY_VERSION, make_deb(OVERLAY_ENTRIES))]
        valid = self.manifest_with(OVERLAY_LINE, packages)
        parsed = sysroot_manifest.parse_text(valid, origin="valid")
        self.assertEqual(parsed.overlays, (sysroot_manifest.Overlay(OVERLAY_NAME, OVERLAY_SRC, OVERLAY_DEST),))
        self.assertNotIn("overlay", parsed.header)

        bad_lines = {
            "unknown package": f"# overlay: no-such-pkg {OVERLAY_SRC} {OVERLAY_DEST}",
            "dest outside usr/include": f"# overlay: {OVERLAY_NAME} {OVERLAY_SRC} usr/lib/xe_drm.h",
            "dotdot in src": f"# overlay: {OVERLAY_NAME} usr/src/../../etc/passwd {OVERLAY_DEST}",
            "dotdot in dest": f"# overlay: {OVERLAY_NAME} {OVERLAY_SRC} usr/include/../lib/xe_drm.h",
            "absolute src": f"# overlay: {OVERLAY_NAME} /usr/src/xe_drm.h {OVERLAY_DEST}",
            "two fields": f"# overlay: {OVERLAY_NAME} {OVERLAY_SRC}",
        }
        for label, line in bad_lines.items():
            with self.subTest(label), self.assertRaises(sysroot_manifest.ManifestError) as ctx:
                sysroot_manifest.parse_text(self.manifest_with(line, packages), origin="bad")
            self.assertIn("overlay", str(ctx.exception), label)

        duplicate = self.manifest_with(OVERLAY_LINE, packages).replace(
            "# top-level", OVERLAY_LINE + "\n# top-level", 1)
        with self.assertRaises(sysroot_manifest.ManifestError) as ctx:
            sysroot_manifest.parse_text(duplicate, origin="dup")
        self.assertIn("duplicate overlay destination", str(ctx.exception))


class NormalizeTest(unittest.TestCase):
    """normalize() and check() on small synthetic trees (no network, no packages)."""

    def setUp(self) -> None:
        self.root = os.path.realpath(tempfile.mkdtemp(prefix="pmon-normalize-test-"))
        self.addCleanup(shutil.rmtree, self.root, True)

    def put(self, rel: str, data: bytes) -> str:
        path = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as fh:
            fh.write(data)
        return path

    def link(self, rel: str, target: str) -> str:
        path = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        os.symlink(target, path)
        return path

    def test_normalize_rewrites_static_named_linker_script(self) -> None:
        self.put("usr/lib/x86_64-linux-gnu/libm-2.35.a", b"static member a\n")
        self.put("usr/lib/x86_64-linux-gnu/libmvec.a", b"static member b\n")
        script = self.put("usr/lib/x86_64-linux-gnu/libm.a",
                          b"/* GNU ld script and/or comment */\n"
                          b"GROUP ( /usr/lib/x86_64-linux-gnu/libm-2.35.a /usr/lib/x86_64-linux-gnu/libmvec.a )\n")
        sysroot.normalize(self.root)
        self.assertTrue(os.path.isfile(script))
        with open(script, encoding="ascii") as fh:
            text = fh.read()
        self.assertNotIn("/usr/lib", text)
        self.assertNotIn("/*", text)
        self.assertIn("GROUP ( libm-2.35.a libmvec.a )", text)
        self.assertEqual(sysroot.check(self.root), [])

    def test_relative_linker_script_operand_is_neither_rewritten_nor_flagged(self) -> None:
        # A "/" inside a relative operand is not the start of an absolute path: "../libfoo.a" must survive normalization
        # and check() must not report it as absolute.
        self.put("usr/lib/libfoo.a", b"static member\n")
        text = b"INPUT ( ../libfoo.a )\n"
        script = self.put("usr/lib/x86_64-linux-gnu/libbar.a", text)
        self.assertEqual(sysroot.script_absolute_paths(text.decode("ascii")), [])
        sysroot.normalize(self.root)
        self.assertTrue(os.path.isfile(script))
        with open(script, "rb") as fh:
            self.assertEqual(fh.read(), text)
        self.assertEqual(sysroot.check(self.root), [])

    def test_absolute_token_pattern_matches_only_token_starts(self) -> None:
        self.assertEqual(sysroot.script_absolute_paths("GROUP ( /usr/lib/a.a /lib/b.so.1 )"), ["/usr/lib/a.a", "/lib/b.so.1"])
        self.assertEqual(sysroot.script_absolute_paths("INPUT ( ../a.a sub/b.a ./c.a )"), [])

    def test_normalize_leaves_elf_and_archives_alone(self) -> None:
        elf = self.put("usr/lib/x86_64-linux-gnu/libfake.so.1", b"\x7fELF GROUP ( /usr/lib/x )\n")
        ar = self.put("usr/lib/x86_64-linux-gnu/libfake.a", b"!<arch>\nGROUP ( /usr/lib/x )\n")
        sysroot.normalize(self.root)
        with open(elf, "rb") as fh:
            self.assertEqual(fh.read(), b"\x7fELF GROUP ( /usr/lib/x )\n")
        with open(ar, "rb") as fh:
            self.assertEqual(fh.read(), b"!<arch>\nGROUP ( /usr/lib/x )\n")

    def test_normalize_removes_dangling_links(self) -> None:
        self.link("usr/lib/x86_64-linux-gnu/libgone.so.1", "/usr/lib/x86_64-linux-gnu/libgone.so.2")
        self.link("usr/lib/x86_64-linux-gnu/libalias.so.1", "libgone.so.1")
        self.put("usr/lib/x86_64-linux-gnu/libc.so.6", b"fake-libc\n")
        self.put("usr/lib/x86_64-linux-gnu/libc_nonshared.a", b"fake\n")
        kept_link = self.link("usr/lib/x86_64-linux-gnu/libok.so.1", "libc.so.6")
        kept_script = self.put("usr/lib/x86_64-linux-gnu/libc.so",
                               b"GROUP ( /usr/lib/x86_64-linux-gnu/libc.so.6 /usr/lib/x86_64-linux-gnu/libc_nonshared.a )\n")
        dropped_script = self.put("usr/lib/gcc/x86_64-linux-gnu/15/libgcc_s.so",
                                  b"/* GNU ld script */\nGROUP ( /lib/x86_64-linux-gnu/libgcc_s.so.1 -lgcc )\n")
        actions = sysroot.normalize(self.root)
        for gone in ("usr/lib/x86_64-linux-gnu/libgone.so.1", "usr/lib/x86_64-linux-gnu/libalias.so.1",
                     "usr/lib/gcc/x86_64-linux-gnu/15/libgcc_s.so"):
            self.assertFalse(os.path.lexists(os.path.join(self.root, gone)), gone)
        self.assertTrue(os.path.lexists(kept_link))
        self.assertTrue(os.path.isfile(kept_script))
        self.assertFalse(os.path.lexists(dropped_script))
        self.assertTrue(any("libgcc_s.so" in action for action in actions))
        self.assertEqual(sysroot.check(self.root), [])

    def test_check_flags_dangling_and_script_violations_when_bypassed(self) -> None:
        self.link("usr/lib/x86_64-linux-gnu/libgone.so.1", "/usr/lib/x86_64-linux-gnu/libgone.so.2")
        self.link("usr/lib/x86_64-linux-gnu/libalias.so.1", "libmissing.so.1")
        self.put("usr/lib/x86_64-linux-gnu/libm.a",
                 b"/* and/or in a comment is not a path */\nGROUP ( /usr/lib/x86_64-linux-gnu/libm-2.35.a )\n")
        self.put("usr/lib/x86_64-linux-gnu/libm-2.35.a", b"static\n")
        self.put("usr/lib/gcc/x86_64-linux-gnu/15/libgcc_s.so",
                 b"GROUP ( libgcc_s.so.1 -lgcc )\n")
        violations = sysroot.check(self.root)
        self.assertTrue(any("libgone.so.1: absolute symlink" in v for v in violations), violations)
        self.assertTrue(any("libalias.so.1: dangling symlink" in v for v in violations), violations)
        self.assertTrue(any("libm.a: linker script absolute path /usr/lib/x86_64-linux-gnu/libm-2.35.a" in v
                            for v in violations), violations)
        self.assertTrue(any("libgcc_s.so: linker script operand libgcc_s.so.1 not found" in v
                            for v in violations), violations)
        self.assertFalse(any("and/or" in v for v in violations), violations)


if __name__ == "__main__":
    unittest.main(verbosity=2)
