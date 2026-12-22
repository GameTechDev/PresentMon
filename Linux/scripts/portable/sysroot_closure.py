#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Minimal package closure for the sysroot manifest (pure functions, no I/O).

apt resolves the full dependency set F of the top-level packages against an empty dpkg status. This module recomputes
the minimal closure from F: a deterministic breadth-first walk over Pre-Depends and Depends that never follows a cut
point, and a guard that rejects any tool package (interpreter, package manager, archiver) left in the result.

Imported only by regenerate-sysroot-manifest.sh (the embedded Python); sysroot.py never reads the manifest through it.
"""

from __future__ import annotations

import collections
import fnmatch
import re

# Tool categories that must never reach the sysroot (D2): interpreters, package managers, archivers.
TOOL_PATTERNS = ("python3*", "libpython3*", "perl*", "libperl*", "dpkg*", "apt*", "libapt-pkg*", "debconf*",
                 "tar", "cpio", "unzip", "zip")
FIELD_NAMES = ("Pre-Depends", "Depends")
_VERSION_RE = re.compile(r"\([^)]*\)")
_ARCH_RE = re.compile(r"\[[^\]]*\]")
_PROFILE_RE = re.compile(r"<[^>]*>")


class ClosureError(Exception):
    """A root package cannot be used (missing from F or declared excluded); the message names it."""


def parse_packages_index(text: str) -> list[dict[str, str]]:
    """Stanzas of a Debian Packages index. Continuation lines are folded into the field they continue."""
    stanzas: list[dict[str, str]] = []
    current: dict[str, str] = {}
    last_key: str | None = None
    for raw in text.splitlines():
        if raw == "":
            if current:
                stanzas.append(current)
            current = {}
            last_key = None
            continue
        if raw[0] in " \t":
            if last_key is not None:
                current[last_key] += "\n" + raw.strip()
            continue
        key, sep, value = raw.partition(":")
        if not sep:
            continue
        last_key = key.strip()
        current[last_key] = value.strip()
    if current:
        stanzas.append(current)
    return stanzas


def parse_depends(field: str) -> list[list[str]]:
    """Clauses of a Depends-style field: each clause is a list of alternative package names.

    Version constraints, architecture restrictions, build profiles and :arch qualifiers are removed; clauses that end up
    without a name are dropped.
    """
    clauses: list[list[str]] = []
    if not field.strip():
        return clauses
    for clause in field.split(","):
        names: list[str] = []
        for alternative in clause.split("|"):
            plain = _PROFILE_RE.sub(" ", _ARCH_RE.sub(" ", _VERSION_RE.sub(" ", alternative)))
            words = plain.split()
            if not words:
                continue
            names.append(words[0].split(":")[0])
        if names:
            clauses.append(names)
    return clauses


def _first_resolvable(clause: list[str], provider: dict[str, str]) -> str | None:
    """The package that the first alternative of a clause resolves to (directly or through Provides), if any."""
    for alternative in clause:
        if alternative in provider:
            return provider[alternative]
    return None


def minimal_closure(roots: list[str], resolved: dict[str, dict[str, str]],
                    excluded: set[str]) -> tuple[list[str], dict[str, str]]:
    """Minimal closure of roots inside the resolved set F. Returns (sorted kept names, parent of each non-root).

    resolved maps package name to its Packages stanza. Each dependency clause takes its first alternative that names a
    package of F directly or through Provides. A clause whose package is excluded is skipped: that package is never
    kept and its subtree is never followed (a cut point). Dependencies that resolve to nothing in F are ignored.
    """
    bad_roots = [name for name in roots if name in excluded]
    if bad_roots:
        raise ClosureError(f"top-level package {bad_roots[0]} is also excluded")
    missing = [name for name in roots if name not in resolved]
    if missing:
        raise ClosureError(f"top-level package {missing[0]} is not in the resolved set")
    provider: dict[str, str] = {}
    for name in sorted(resolved):
        provider.setdefault(name, name)
    for name in sorted(resolved):
        for clause in parse_depends(resolved[name].get("Provides", "")):
            for virtual in clause:
                provider.setdefault(virtual, name)
    kept = set(roots)
    parent: dict[str, str] = {}
    queue = collections.deque(sorted(set(roots)))
    while queue:
        name = queue.popleft()
        for field in FIELD_NAMES:
            for clause in parse_depends(resolved[name].get(field, "")):
                target = _first_resolvable(clause, provider)
                if target is None or target in excluded:
                    continue
                if target not in kept:
                    kept.add(target)
                    parent[target] = name
                    queue.append(target)
    return sorted(kept), parent


def find_tool_packages(names: list[str]) -> list[str]:
    """Names matching a tool category pattern, sorted."""
    return sorted(name for name in names if any(fnmatch.fnmatchcase(name, pattern) for pattern in TOOL_PATTERNS))


def tool_violations(top: list[str], kept: list[str], parent: dict[str, str]) -> list[str]:
    """One message per tool package in the closure: '<pkg> (top-level)' or '<pkg> (pulled in by <parent>)'."""
    messages: list[str] = []
    for name in find_tool_packages(kept):
        if name in top:
            messages.append(f"{name} (top-level)")
        else:
            messages.append(f"{name} (pulled in by {parent.get(name, '?')})")
    return messages
