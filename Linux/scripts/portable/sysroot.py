#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Acquire, verify, normalize and report the pinned glibc baseline sysroot (portable build).

Subcommands:
  ensure  acquire the sysroot into the per-user cache when no valid copy exists; print its root/ path on stdout
  path    print the root/ path of a valid cached sysroot (exit 1 when none)
  report  print the glibc version and libstdc++ GCC release of a sysroot root/
  check   verify self-containment of a sysroot root/ (exit 1 listing every violation)
  info    print one manifest header value, or the manifest digest with the key 'digest'
  key     print the cache key of the manifest (format version plus manifest digest)

Progress and errors go to stderr. Stdout carries only the requested value. Nothing falls back to host libraries.
"""

from __future__ import annotations

import argparse
import fcntl
import glob
import hashlib
import http.client
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.request

import sysroot_manifest

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_MANIFEST = os.path.join(SCRIPT_DIR, "sysroot.manifest")
DOWNLOAD_TIMEOUT_S = 60
DOWNLOAD_ATTEMPTS = 6
# Client errors that retrying cannot fix (403, 404, ...); 408 and 429 stay retryable like every 5xx.
PERMANENT_HTTP_ERRORS = frozenset(code for code in range(400, 500) if code not in (408, 429))
TRIPLET = "x86_64-linux-gnu"
GCC_RELEASE_DIR = "usr/lib/gcc/x86_64-linux-gnu/15"
PKGCONFIG_DIRS = ("usr/lib/x86_64-linux-gnu/pkgconfig", "usr/lib/pkgconfig", "usr/share/pkgconfig")
DROP_DIRS = ("usr/share/doc", "usr/share/man", "usr/share/info", "usr/share/locale", "usr/share/lintian", "var")
# An absolute path token starts with "/" at the start of a token; a "/" inside a relative operand (../libfoo.a, a/b.a) is
# not one.
ABS_TOKEN_RE = re.compile(r"(?<![A-Za-z0-9_.+\-])/[A-Za-z0-9_./+\-]+")
# Acquisition and normalization format of a cached sysroot. Bump it when the unpack, normalization or verification rules
# change in a way that yields different bytes for the same manifest (D3). The cache key includes it, so an entry built
# by the previous format is never selected; it stays on disk until the user removes it.
FORMAT_VERSION = 2
# Files the acceptance step requires: the link inputs the portable build resolves through the sysroot (-lc, -lm, the
# static libstdc++ and libgcc objects). Over-pruning normalization fails here, loudly.
LINK_INPUTS = (
    "usr/lib/x86_64-linux-gnu/libc.so",
    "usr/lib/x86_64-linux-gnu/libm.so",
    "usr/lib/x86_64-linux-gnu/libm.a",
    f"{GCC_RELEASE_DIR}/libstdc++.a",
    f"{GCC_RELEASE_DIR}/libgcc.a",
    f"{GCC_RELEASE_DIR}/libgcc_eh.a",
)
LINKER_SCRIPT_MAX_BYTES = 64 * 1024
LINKER_SCRIPT_KEYWORDS = frozenset({"GROUP", "INPUT", "OUTPUT_FORMAT", "OUTPUT_ARCH"})
SCRIPT_KEYWORD_OPERANDS = frozenset({"GROUP", "INPUT", "AS_NEEDED"})
SCRIPT_COMMENT_RE = re.compile(r"/\*.*?\*/", re.S)
SCRIPT_LEAD_RE = re.compile(r"\s*([A-Za-z_]+)")
SCRIPT_OUTPUT_RE = re.compile(r"OUTPUT_(?:FORMAT|ARCH)\s*\([^)]*\)")
SCRIPT_OPERAND_RE = re.compile(r"[^\s()]+")


class SysrootError(Exception):
    """Expected acquisition or verification failure; the message names the item and the cause."""


def log(message: str) -> None:
    """Write one progress or error line to stderr with the sysroot prefix."""
    print(f"sysroot: {message}", file=sys.stderr)


def cache_root(override: str | None) -> str:
    """Return the cache directory: explicit override, PMON_SYSROOT_CACHE_DIR, or the XDG cache default."""
    if override:
        return os.path.abspath(override)
    env = os.environ.get("PMON_SYSROOT_CACHE_DIR")
    if env:
        return os.path.abspath(env)
    xdg = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(xdg, "presentmon-linux", "sysroot")


def sysroot_key(manifest: sysroot_manifest.Manifest) -> str:
    """Cache key of a sysroot: the acquisition format version combined with the manifest digest (read at call time)."""
    text = "pmon-sysroot-format-%d:%s" % (FORMAT_VERSION, manifest.digest)
    return hashlib.sha256(text.encode("ascii")).hexdigest()


def entry_dir(cache: str, key: str) -> str:
    """Directory of the published sysroot for one cache key."""
    return os.path.join(cache, key)


def is_valid(cache: str, key: str) -> bool:
    """A published entry is valid only when VALID exists and its first line equals the cache key."""
    marker = os.path.join(entry_dir(cache, key), "VALID")
    try:
        with open(marker, encoding="ascii") as fh:
            return fh.readline().strip() == key
    except OSError:
        return False


def _is_inside(path: str, root: str) -> bool:
    """True when path (normalized) lies inside root (normalized), comparing with a trailing separator."""
    p = os.path.normpath(path)
    r = os.path.normpath(root)
    return p == r or p.startswith(r + os.sep)


def _find_tool(name: str) -> str | None:
    return shutil.which(name)


def _download(package: sysroot_manifest.Package, dest: str) -> None:
    """Fetch one package to dest with bounded retries. Raises SysrootError naming the package."""
    last = "unknown error"
    for attempt in range(1, DOWNLOAD_ATTEMPTS + 1):
        try:
            with urllib.request.urlopen(package.url, timeout=DOWNLOAD_TIMEOUT_S) as resp, open(dest, "wb") as out:
                shutil.copyfileobj(resp, out)
                expected = resp.headers.get("Content-Length")
                # http.client ends a short non-chunked body silently, so compare the length here to retry it.
                if expected is not None and expected.isdigit() and out.tell() != int(expected):
                    raise OSError(f"truncated download: received {out.tell()} of {expected} bytes")
            return
        except (OSError, ValueError, http.client.HTTPException) as exc:
            last = str(exc)
            if isinstance(exc, urllib.error.HTTPError) and exc.code in PERMANENT_HTTP_ERRORS:
                break
            if attempt < DOWNLOAD_ATTEMPTS:
                # The snapshot servers return transient 5xx under load; back off 5, 10, 20, 40, 80 s.
                delay = 5 * (2 ** (attempt - 1))
                log(f"{package.name} {package.version}: attempt {attempt} failed ({last}); retrying in {delay} s")
                time.sleep(delay)
    raise SysrootError(f"{package.name} {package.version}: download failed: {last}")


def _sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _data_tar_bytes(deb: str, package: sysroot_manifest.Package) -> bytes:
    """Return the plain (uncompressed) data tar of one .deb: dpkg-deb --fsys-tarfile, or ar plus zstd/xz/gzip."""
    if _find_tool("dpkg-deb"):
        proc = subprocess.run(["dpkg-deb", "--fsys-tarfile", deb], capture_output=True, check=False)
        if proc.returncode != 0:
            raise SysrootError(f"{package.name} {package.version}: dpkg-deb failed: "
                               f"{proc.stderr.decode(errors='replace').strip()}")
        return proc.stdout
    if not _find_tool("ar"):
        raise SysrootError("required tool 'dpkg-deb' (or 'ar' plus 'tar') not found")
    listing = subprocess.run(["ar", "t", deb], capture_output=True, text=True, check=False)
    if listing.returncode != 0:
        raise SysrootError(f"{package.name} {package.version}: ar failed to list the archive")
    members = [m for m in listing.stdout.split() if m.startswith("data.tar")]
    if len(members) != 1:
        raise SysrootError(f"{package.name} {package.version}: expected one data.tar member, found {len(members)}")
    member = members[0]
    data = subprocess.run(["ar", "p", deb, member], capture_output=True, check=False)
    if data.returncode != 0:
        raise SysrootError(f"{package.name} {package.version}: ar failed to extract {member}")
    if member.endswith(".zst"):
        if not _find_tool("zstd"):
            raise SysrootError(f"required tool 'zstd' not found (needed to unpack {package.name})")
        decompress = ["zstd", "-dc"]
    elif member.endswith(".xz"):
        decompress = ["xz", "-dc"]
    elif member.endswith(".gz"):
        decompress = ["gzip", "-dc"]
    else:
        decompress = ["cat"]
    tool_name = decompress[0]
    if tool_name != "cat" and not _find_tool(tool_name):
        raise SysrootError(f"required tool '{tool_name}' not found (needed to unpack {package.name})")
    plain = subprocess.run(decompress, input=data.stdout, capture_output=True, check=False)
    if plain.returncode != 0:
        raise SysrootError(f"{package.name} {package.version}: {tool_name} failed to decompress {member}")
    return plain.stdout


def _extract_deb(deb: str, package: sysroot_manifest.Package, dest: str) -> None:
    """Unpack one .deb into dest. Uses dpkg-deb when present, otherwise ar plus tar (with zstd or xz as needed)."""
    if _find_tool("dpkg-deb"):
        proc = subprocess.run(["dpkg-deb", "-x", deb, dest], capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            raise SysrootError(f"{package.name} {package.version}: dpkg-deb failed: {proc.stderr.strip()}")
        return
    plain = _data_tar_bytes(deb, package)
    if not _find_tool("tar"):
        raise SysrootError("required tool 'dpkg-deb' (or 'ar' plus 'tar') not found")
    tar = subprocess.run(["tar", "-x", "--no-same-owner", "-C", dest], input=plain, capture_output=True, check=False)
    if tar.returncode != 0:
        raise SysrootError(f"{package.name} {package.version}: tar failed: {tar.stderr.decode(errors='replace').strip()}")


def _extract_overlay(deb: str, package: sysroot_manifest.Package, overlays: list[sysroot_manifest.Overlay],
                     root: str) -> None:
    """Take only the listed regular files of an overlay package into root. Additive: never overwrites anything."""
    prefix = f"{package.name} {package.version}:"
    data = _data_tar_bytes(deb, package)
    try:
        archive = tarfile.open(fileobj=io.BytesIO(data), mode="r:")
    except tarfile.TarError as exc:
        raise SysrootError(f"{prefix} overlay archive unreadable: {exc}") from exc
    with archive:
        members: dict[str, tarfile.TarInfo] = {}
        for info in archive.getmembers():
            members.setdefault(os.path.normpath(info.name), info)
        for overlay in overlays:
            info = members.get(os.path.normpath(overlay.src))
            if info is None:
                raise SysrootError(f"{prefix} overlay file {overlay.src} not found in package")
            if not info.isreg():
                raise SysrootError(f"{prefix} overlay file {overlay.src} is not a regular file")
            target = os.path.join(root, overlay.dest)
            if os.path.lexists(target):
                raise SysrootError(f"{prefix} overlay destination {overlay.dest} already exists")
            source = archive.extractfile(info)
            if source is None:
                raise SysrootError(f"{prefix} overlay file {overlay.src} could not be read")
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with source, open(target, "wb") as out:
                shutil.copyfileobj(source, out)
            os.chmod(target, 0o644)
            log(f"overlay {overlay.dest} from {package.name}")


def _merge_into(root: str, src: str, dst: str) -> None:
    """Move every entry of src into dst; directories present on both sides merge recursively; other collisions fail."""
    for name in sorted(os.listdir(src)):
        s = os.path.join(src, name)
        d = os.path.join(dst, name)
        if os.path.lexists(d):
            if os.path.isdir(s) and not os.path.islink(s) and os.path.isdir(d) and not os.path.islink(d):
                _merge_into(root, s, d)
                os.rmdir(s)
                continue
            raise SysrootError(f"merged-usr collision at {os.path.relpath(d, root)}")
        shutil.move(s, d)


def strip_script_comments(text: str) -> str:
    """Remove /* ... */ comments from linker script text (non-greedy, across lines)."""
    return SCRIPT_COMMENT_RE.sub(" ", text)


def is_linker_script(path: str) -> bool:
    """Content test for a GNU ld script, independent of the file name.

    A regular, non-symlink, ASCII file of at most LINKER_SCRIPT_MAX_BYTES whose first token (after comments) is a script
    keyword. ELF objects and ar archives are never scripts.
    """
    if os.path.islink(path) or not os.path.isfile(path):
        return False
    if os.path.getsize(path) > LINKER_SCRIPT_MAX_BYTES:
        return False
    with open(path, "rb") as fh:
        raw = fh.read(LINKER_SCRIPT_MAX_BYTES)
    if raw[:4] == b"\x7fELF" or raw[:8] == b"!<arch>\n":
        return False
    try:
        text = raw.decode("ascii")
    except UnicodeDecodeError:
        return False
    lead = SCRIPT_LEAD_RE.match(strip_script_comments(text))
    return lead is not None and lead.group(1) in LINKER_SCRIPT_KEYWORDS


def script_absolute_paths(text: str) -> list[str]:
    """Absolute path tokens of a linker script, comments excluded (so 'and/or' in a comment is never a path)."""
    return ABS_TOKEN_RE.findall(strip_script_comments(text))


def script_operands(text: str) -> list[str]:
    """File operands of a linker script: tokens that are neither keywords, -l options nor OUTPUT_* arguments."""
    stripped = SCRIPT_OUTPUT_RE.sub(" ", strip_script_comments(text))
    operands: list[str] = []
    for token in SCRIPT_OPERAND_RE.findall(stripped):
        if token in SCRIPT_KEYWORD_OPERANDS or token.startswith("-"):
            continue
        operands.append(token)
    return operands


def _missing_operands(path: str, root: str) -> list[str]:
    """Operands of the linker script at path that resolve in none of its candidate locations."""
    with open(path, encoding="ascii") as fh:
        text = fh.read()
    lib_dirs = (os.path.dirname(path), os.path.join(root, "usr", "lib", TRIPLET), os.path.join(root, "usr", "lib"))
    missing: list[str] = []
    for operand in script_operands(text):
        if operand.startswith("/"):
            candidates = [os.path.join(root, operand.lstrip("/"))]
        else:
            candidates = [os.path.join(directory, operand) for directory in lib_dirs]
        if not any(os.path.exists(candidate) for candidate in candidates):
            missing.append(operand)
    return missing


def _usr_lib_files(root: str) -> list[str]:
    """Regular non-symlink files under usr/lib (scripts are looked for there only)."""
    found: list[str] = []
    for dp, _dns, fns in os.walk(os.path.join(root, "usr", "lib")):
        for name in fns:
            p = os.path.join(dp, name)
            if not os.path.islink(p):
                found.append(p)
    return found


def _prune_broken(root: str) -> list[str]:
    """Remove dangling symlinks and linker scripts with a missing operand, to a fixpoint. Returns removed paths."""
    removed: list[str] = []
    changed = True
    while changed:
        changed = False
        for dp, dns, fns in os.walk(root):
            for name in dns + fns:
                p = os.path.join(dp, name)
                if os.path.islink(p) and not os.path.exists(p):
                    os.unlink(p)
                    removed.append(_rel_posix(root, p))
                    changed = True
            for name in fns:
                p = os.path.join(dp, name)
                if os.path.islink(p) or not os.path.isfile(p):
                    continue
                if _is_usr_lib(root, p) and is_linker_script(p) and _missing_operands(p, root):
                    os.unlink(p)
                    removed.append(_rel_posix(root, p))
                    changed = True
    return removed


def _is_usr_lib(root: str, path: str) -> bool:
    """True when path lies under root/usr/lib."""
    return _is_inside(path, os.path.join(root, "usr", "lib"))


def normalize(root: str) -> list[str]:
    """Apply plan 2.3 normalization in place. Returns human-readable actions for logging."""
    actions: list[str] = []
    for d in ("bin", "sbin", "lib", "lib64"):
        src = os.path.join(root, d)
        if os.path.isdir(src) and not os.path.islink(src):
            dst = os.path.join(root, "usr", d)
            os.makedirs(dst, exist_ok=True)
            _merge_into(root, src, dst)
            os.rmdir(src)
            os.symlink(os.path.join("usr", d), src)
            actions.append(f"merged {d} into usr/{d}")
    rewritten = 0
    for dp, dns, fns in os.walk(root):
        for name in dns + fns:
            p = os.path.join(dp, name)
            if os.path.islink(p):
                target = os.readlink(p)
                if os.path.isabs(target):
                    rel = os.path.relpath(os.path.join(root, target.lstrip("/")), dp)
                    os.unlink(p)
                    os.symlink(rel, p)
                    rewritten += 1
    actions.append(f"absolute symlinks made relative: {rewritten}")
    for d in DROP_DIRS:
        target = os.path.join(root, d)
        if os.path.isdir(target) and not os.path.islink(target):
            shutil.rmtree(target)
    scripts = 0
    for p in _usr_lib_files(root):
        if not is_linker_script(p):
            continue
        with open(p, encoding="ascii") as fh:
            text = fh.read()
        new = ABS_TOKEN_RE.sub(lambda m: os.path.basename(m.group(0)), strip_script_comments(text))
        if new != text:
            with open(p, "w", encoding="ascii", newline="\n") as fh:
                fh.write(new)
            scripts += 1
    actions.append(f"linker scripts rewritten to bare names: {scripts}")
    pruned = _prune_broken(root)
    actions.append(f"dangling links and scripts with missing operands removed: {len(pruned)}")
    for removed in pruned:
        actions.append(f"removed {removed}")
    pc_vars = 0
    for dp, _dns, fns in os.walk(root):
        if _rel_posix(root, dp) not in PKGCONFIG_DIRS:
            continue
        for name in fns:
            if not name.endswith(".pc"):
                continue
            p = os.path.join(dp, name)
            out_lines = []
            with open(p, encoding="utf-8", errors="replace") as fh:
                for line in fh.read().splitlines():
                    m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)=(/.*)$", line)
                    if m:
                        rel = os.path.relpath(os.path.join(root, m.group(2).lstrip("/")), dp)
                        line = f"{m.group(1)}=${{pcfiledir}}/{rel}"
                        pc_vars += 1
                    out_lines.append(line)
            with open(p, "w", encoding="utf-8", newline="\n") as fh:
                fh.write("\n".join(out_lines) + "\n")
    actions.append(f"pkg-config variables made relative: {pc_vars}")
    return actions


def _rel_posix(root: str, path: str) -> str:
    """Path of path relative to root, with forward slashes ('.' for root itself)."""
    return os.path.relpath(path, root).replace(os.sep, "/")


def _pc_violations(rel: str, pc_dir: str, lines: list[str], real_root: str) -> list[str]:
    """Violations of one pkg-config file: variable values that are absolute or expand to a path outside the root.

    Variable references (including the built-in ${pcfiledir}) are expanded from the assignments earlier in the file.
    An absolute variable value is a violation; so is any value that expands to a path outside the root. A value that
    still holds a reference afterwards, or that is not a path, is not judged. Cflags and Libs fields are not judged
    here: the host-leakage check judges the flag paths of the build.
    """
    violations: list[str] = []
    variables = {"pcfiledir": pc_dir}

    def expand(value: str) -> str:
        return re.sub(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}", lambda r: variables.get(r.group(1), r.group(0)), value)

    def escapes(expanded: str) -> bool:
        if "${" in expanded or not expanded.startswith("/"):
            return False
        return not _is_inside(os.path.realpath(expanded), real_root)

    for line in lines:
        m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)=(.*)$", line)
        if not m:
            continue
        name, value = m.group(1), m.group(2).strip()
        if value.startswith("/"):
            violations.append(f"{rel}: pkg-config {name} is an absolute path {value}")
            continue
        expanded = expand(value)
        variables[name] = expanded
        if escapes(expanded):
            violations.append(f"{rel}: pkg-config {name} resolves outside the sysroot ({value})")
    return violations


def check(root: str) -> list[str]:
    """Return every self-containment violation under root (empty list when self-contained)."""
    if not os.path.isdir(root):
        # os.walk yields nothing for a missing path or a regular file, which would report a mistyped root as clean.
        return [f"{root}: sysroot root is not a directory"]
    violations: list[str] = []
    real_root = os.path.realpath(root)
    for dp, dns, fns in os.walk(root):
        for name in dns + fns:
            p = os.path.join(dp, name)
            rel = os.path.relpath(p, root)
            if os.path.islink(p):
                target = os.readlink(p)
                if os.path.isabs(target):
                    violations.append(f"{rel}: absolute symlink -> {target}")
                    continue
                # Fully resolved (symlinked directories on the way are followed): normpath alone would collapse ".."
                # across a directory link and accept a link that really leaves the sysroot.
                resolved = os.path.realpath(p)
                if not _is_inside(resolved, real_root):
                    violations.append(f"{rel}: symlink escapes sysroot -> {target}")
                elif not os.path.exists(p):
                    violations.append(f"{rel}: dangling symlink -> {target}")
        for name in fns:
            p = os.path.join(dp, name)
            if os.path.islink(p):
                continue
            rel = os.path.relpath(p, root)
            if _is_usr_lib(root, p) and is_linker_script(p):
                with open(p, encoding="ascii") as fh:
                    text = fh.read()
                for token in script_absolute_paths(text):
                    violations.append(f"{rel}: linker script absolute path {token}")
                for operand in _missing_operands(p, root):
                    violations.append(f"{rel}: linker script operand {operand} not found")
            if name.endswith(".pc") and "pkgconfig" in rel.split(os.sep):
                with open(p, encoding="utf-8", errors="replace") as fh:
                    violations.extend(_pc_violations(rel, dp, fh.read().splitlines(), real_root))
    return violations


def _acceptance(root: str, baseline: str) -> None:
    """Plan 2.3 step 6: the sysroot must report the manifest glibc baseline and GCC 15 libstdc++ headers."""
    for rel in LINK_INPUTS:
        if not os.path.exists(os.path.join(root, rel)):
            raise SysrootError(f"link input {rel} is missing from the sysroot")
    got = glibc_version(root)
    if got != baseline:
        raise SysrootError(f"glibc {got} does not match baseline {baseline}")
    release = gcc_release(root)
    if release != "15":
        raise SysrootError(f"libstdc++ headers report GCC release {release}, expected 15")


def glibc_version(root: str) -> str:
    """Return major.minor from usr/include/features.h of a sysroot root/."""
    path = os.path.join(root, "usr", "include", "features.h")
    try:
        with open(path, encoding="ascii", errors="replace") as fh:
            text = fh.read()
    except OSError as exc:
        raise SysrootError(f"cannot read {path}: {exc}") from exc
    major = re.search(r"^#define\s+__GLIBC__\s+(\d+)", text, re.M)
    minor = re.search(r"^#define\s+__GLIBC_MINOR__\s+(\d+)", text, re.M)
    if not major or not minor:
        raise SysrootError("usr/include/features.h does not define __GLIBC__ and __GLIBC_MINOR__")
    return f"{major.group(1)}.{minor.group(1)}"


def gcc_release(root: str) -> str:
    """Return _GLIBCXX_RELEASE from the sysroot libstdc++ headers."""
    matches = glob.glob(os.path.join(root, "usr", "include", "**", "c++", "15", "bits", "c++config.h"), recursive=True)
    if not matches:
        raise SysrootError("libstdc++ c++config.h for GCC 15 not found")
    with open(matches[0], encoding="ascii", errors="replace") as fh:
        text = fh.read()
    m = re.search(r"^#define\s+_GLIBCXX_RELEASE\s+(\d+)", text, re.M)
    if not m:
        raise SysrootError("_GLIBCXX_RELEASE not defined in c++config.h")
    return m.group(1)


def acquire(manifest: sysroot_manifest.Manifest, cache: str) -> str:
    """Acquire the sysroot for manifest under the cache lock. Returns the published root/ path."""
    digest = manifest.digest
    key = sysroot_key(manifest)
    baseline = manifest.header["glibc-baseline"]
    os.makedirs(cache, exist_ok=True)
    lock_path = os.path.join(cache, f"{key}.lock")
    with open(lock_path, "w", encoding="ascii") as lock_fh:
        fcntl.flock(lock_fh.fileno(), fcntl.LOCK_EX)
        if is_valid(cache, key):
            return os.path.join(entry_dir(cache, key), "root")
        for debris in glob.glob(os.path.join(cache, f".staging-{key}-*")):
            shutil.rmtree(debris, ignore_errors=True)
        staging = os.path.join(cache, f".staging-{key}-{os.getpid()}")
        os.makedirs(os.path.join(staging, "dl"))
        os.makedirs(os.path.join(staging, "root"))
        try:
            if not _find_tool("dpkg-deb") and (not _find_tool("ar") or not _find_tool("tar")):
                raise SysrootError("required tool 'dpkg-deb' (or 'ar' plus 'tar') not found")
            root = os.path.join(staging, "root")
            overlay_names = {overlay.package for overlay in manifest.overlays}
            overlay_debs: list[tuple[sysroot_manifest.Package, str]] = []
            for package in manifest.packages:
                deb = os.path.join(staging, "dl", f"{package.name}_{package.version.replace(':', '%3a')}.deb")
                log(f"fetch {package.name} {package.version}")
                _download(package, deb)
                actual = _sha256_file(deb)
                if actual != package.sha256:
                    raise SysrootError(
                        f"{package.name} {package.version}: sha256 mismatch (expected {package.sha256}, got {actual})")
                if package.name in overlay_names:
                    # Overlay packages are never unpacked wholesale; only their listed files are taken, after the rest.
                    overlay_debs.append((package, deb))
                    continue
                _extract_deb(deb, package, root)
                os.unlink(deb)
            for package, deb in overlay_debs:
                selected = [overlay for overlay in manifest.overlays if overlay.package == package.name]
                _extract_overlay(deb, package, selected, root)
            log("normalizing")
            for action in normalize(root):
                log(action)
            violations = check(root)
            if violations:
                raise SysrootError("self-containment violations: " + "; ".join(violations[:20]))
            _acceptance(root, baseline)
            shutil.rmtree(os.path.join(staging, "dl"))
            with open(os.path.join(staging, "VALID"), "w", encoding="ascii", newline="\n") as fh:
                fh.write(f"{key}\nglibc-baseline: {baseline}\nformat: {FORMAT_VERSION}\nmanifest-sha256: {digest}\n")
            final = entry_dir(cache, key)
            if os.path.lexists(final):
                shutil.rmtree(final)
            os.rename(staging, final)
            log(f"published {final}")
            return os.path.join(final, "root")
        except BaseException:
            shutil.rmtree(staging, ignore_errors=True)
            raise


def cmd_ensure(args: argparse.Namespace) -> int:
    manifest = sysroot_manifest.load(args.manifest)
    cache = cache_root(args.cache_dir)
    key = sysroot_key(manifest)
    if is_valid(cache, key):
        print(os.path.join(entry_dir(cache, key), "root"))
        return 0
    try:
        root = acquire(manifest, cache)
    except SysrootError as exc:
        log(str(exc))
        return 1
    print(root)
    return 0


def cmd_path(args: argparse.Namespace) -> int:
    manifest = sysroot_manifest.load(args.manifest)
    cache = cache_root(args.cache_dir)
    key = sysroot_key(manifest)
    if not is_valid(cache, key):
        log("no valid cached sysroot for this manifest (run sysroot.py ensure)")
        return 1
    print(os.path.join(entry_dir(cache, key), "root"))
    return 0


def cmd_report(args: argparse.Namespace) -> int:
    try:
        print(f"glibc {glibc_version(args.root)}")
        print(f"libstdc++ headers: GCC {gcc_release(args.root)}")
    except SysrootError as exc:
        log(str(exc))
        return 1
    return 0


def cmd_check(args: argparse.Namespace) -> int:
    violations = check(args.root)
    for line in violations:
        print(line, file=sys.stderr)
    if violations:
        log(f"{len(violations)} self-containment violation(s)")
        return 1
    print("self-contained")
    return 0


def cmd_info(args: argparse.Namespace) -> int:
    manifest = sysroot_manifest.load(args.manifest)
    if args.key == "digest":
        print(manifest.digest)
        return 0
    if args.key not in manifest.header:
        log(f"manifest has no header '{args.key}'")
        return 1
    print(manifest.header[args.key])
    return 0


def cmd_key(args: argparse.Namespace) -> int:
    print(sysroot_key(sysroot_manifest.load(args.manifest)))
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name, func in (("ensure", cmd_ensure), ("path", cmd_path)):
        p = sub.add_parser(name)
        p.add_argument("--manifest", default=DEFAULT_MANIFEST)
        p.add_argument("--cache-dir", default=None)
        p.set_defaults(func=func)
    p = sub.add_parser("report")
    p.add_argument("root")
    p.set_defaults(func=cmd_report)
    p = sub.add_parser("check")
    p.add_argument("root")
    p.set_defaults(func=cmd_check)
    p = sub.add_parser("info")
    p.add_argument("key")
    p.add_argument("--manifest", default=DEFAULT_MANIFEST)
    p.set_defaults(func=cmd_info)
    p = sub.add_parser("key")
    p.add_argument("--manifest", default=DEFAULT_MANIFEST)
    p.set_defaults(func=cmd_key)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except sysroot_manifest.ManifestError as exc:
        log(str(exc))
        return 1


if __name__ == "__main__":
    sys.exit(main())
