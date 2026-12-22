#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Parse and digest the pinned sysroot manifest (pmon-sysroot-manifest version 1).

The manifest is the single definition of the glibc baseline (header glibc-baseline). Every other portable component reads
it through this module or through scripts/portable/sysroot.py info.

Overlay header lines take named files from one extra pinned package into the sysroot; they are parsed into
Manifest.overlays and are never stored in the header dict.
"""

from __future__ import annotations

import hashlib
import re
from dataclasses import dataclass, field

_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
_HEADER_RE = re.compile(r"^# ([a-z0-9-]+): (.*)$")
_GLIBC_RE = re.compile(r"^[0-9]+\.[0-9]+$")
_ALLOWED_URL_PREFIXES = ("https://", "file://", "http://127.0.0.1:", "http://127.0.0.1/")
_OVERLAY_DEST_PREFIX = "usr/include/"
REQUIRED_HEADERS = (
    "pmon-sysroot-manifest",
    "glibc-baseline",
    "gcc-version",
    "ubuntu-snapshot",
    "ppa-snapshot",
    "top-level",
)


class ManifestError(Exception):
    """Raised for any malformed manifest; the message names the offending line."""


@dataclass(frozen=True)
class Package:
    """One pinned package: name, exact version, SHA-256 of the .deb, and the snapshot URL."""

    name: str
    version: str
    sha256: str
    url: str


@dataclass(frozen=True)
class Overlay:
    """One file taken from an overlay package: package name, file path inside its .deb, destination under the sysroot."""

    package: str
    src: str
    dest: str


@dataclass(frozen=True)
class Manifest:
    """Parsed manifest: header key/value pairs, package entries, overlays, and the SHA-256 of the raw file bytes."""

    header: dict = field(default_factory=dict)
    packages: tuple = ()
    digest: str = ""
    overlays: tuple = ()


def _bad_path(path: str) -> bool:
    """True for absolute paths, ./ prefixes, empty paths, and any '..' component."""
    if not path or path.startswith("/") or path.startswith("./"):
        return True
    return ".." in path.split("/")


def parse_text(text: str, origin: str = "<manifest>") -> Manifest:
    """Parse manifest text. Raises ManifestError naming the line number on malformed input."""
    header: dict = {}
    packages: list[Package] = []
    overlay_lines: list[tuple[int, Overlay]] = []
    seen_names: set[str] = set()
    for lineno, raw in enumerate(text.splitlines(), start=1):
        if not raw.isascii():
            raise ManifestError(f"{origin}:{lineno}: non-ASCII character")
        if raw.strip() == "":
            continue
        if raw.startswith("#"):
            m = _HEADER_RE.match(raw)
            if not m:
                raise ManifestError(f"{origin}:{lineno}: malformed header line: {raw!r}")
            if m.group(1) == "overlay":
                fields = m.group(2).split()
                if len(fields) != 3:
                    raise ManifestError(f"{origin}:{lineno}: overlay expects 3 fields (package src dest), got {len(fields)}")
                overlay_lines.append((lineno, Overlay(package=fields[0], src=fields[1], dest=fields[2])))
                continue
            header[m.group(1)] = m.group(2).strip()
            continue
        fields = raw.split()
        if len(fields) != 4:
            raise ManifestError(f"{origin}:{lineno}: expected 4 fields (name version sha256 url), got {len(fields)}")
        name, version, sha256, url = fields
        if not _SHA256_RE.match(sha256):
            raise ManifestError(f"{origin}:{lineno}: {name}: sha256 is not 64 lowercase hex digits")
        if not url.startswith(_ALLOWED_URL_PREFIXES):
            raise ManifestError(f"{origin}:{lineno}: {name}: URL scheme not allowed: {url}")
        if name in seen_names:
            raise ManifestError(f"{origin}:{lineno}: duplicate package {name}")
        seen_names.add(name)
        packages.append(Package(name=name, version=version, sha256=sha256, url=url))
    for key in REQUIRED_HEADERS:
        if key not in header:
            raise ManifestError(f"{origin}: missing header '{key}'")
    if header["pmon-sysroot-manifest"] != "1":
        raise ManifestError(f"{origin}: unsupported manifest version {header['pmon-sysroot-manifest']}")
    if not _GLIBC_RE.match(header["glibc-baseline"]):
        raise ManifestError(f"{origin}: glibc-baseline must look like 2.35 (got {header['glibc-baseline']})")
    if not packages:
        raise ManifestError(f"{origin}: no package entries")
    overlays: list[Overlay] = []
    seen_dests: set[str] = set()
    for lineno, overlay in overlay_lines:
        if overlay.package not in seen_names:
            raise ManifestError(f"{origin}:{lineno}: overlay package {overlay.package} is not a package line in this manifest")
        if _bad_path(overlay.src):
            raise ManifestError(f"{origin}:{lineno}: overlay src must be a relative path without '..': {overlay.src}")
        if not overlay.dest.startswith(_OVERLAY_DEST_PREFIX) or _bad_path(overlay.dest):
            raise ManifestError(
                f"{origin}:{lineno}: overlay dest must be under {_OVERLAY_DEST_PREFIX} without '..': {overlay.dest}")
        if overlay.dest in seen_dests:
            raise ManifestError(f"{origin}:{lineno}: duplicate overlay destination {overlay.dest}")
        seen_dests.add(overlay.dest)
        overlays.append(overlay)
    return Manifest(header=header, packages=tuple(packages), overlays=tuple(overlays))


def load(path: str) -> Manifest:
    """Read a manifest file and attach the SHA-256 of its raw bytes as the digest."""
    with open(path, "rb") as fh:
        data = fh.read()
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError as exc:
        raise ManifestError(f"{path}: not ASCII text") from exc
    parsed = parse_text(text, origin=path)
    return Manifest(header=parsed.header, packages=parsed.packages, digest=hashlib.sha256(data).hexdigest(),
                    overlays=parsed.overlays)
