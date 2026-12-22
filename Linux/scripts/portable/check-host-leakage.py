#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Verify that a portable build tree references nothing outside its sysroot, source tree, build tree, or clang resource dir.

Checks (every offender is listed before the exit):
  a. include, library, and search-path flags in compile_commands.json and build.ninja (-I -isystem -idirafter -iquote
     -L -B --sysroot --gcc-install-dir), and bare absolute library or object operands (.a .so .o), that resolve
     (symlinks followed) outside the allowed roots;
  b. the compiler's own C++ #include search list (clang -v -E) for the portable flags;
  c. the startup files and runtime libraries the link uses (crt1.o, crti.o, crtbeginS.o, libc.so, libstdc++.a,
     libgcc.a, libgcc_eh.a) resolve inside the sysroot;
  d. no compile command names the sysroot's own usr/include explicitly (-I, -isystem, -idirafter, -iquote,
     -cxx-isystem, -c-isystem, or -iwithsysroot), in any spelling that resolves to it, and no
     -iwithsysroot path resolves outside the sysroot.

Linker arguments forwarded through -Wl, and -Xlinker are checked like direct ones.

Exit 0 when clean, 1 when any offender is found, 2 on usage or environment errors.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import subprocess
import sys

# Sibling module of this directory: the GCC installation directory is the acquisition tool's constant.
from sysroot import GCC_RELEASE_DIR

RUNTIME_FILES = ("crt1.o", "crti.o", "crtbeginS.o", "libc.so", "libstdc++.a", "libgcc.a", "libgcc_eh.a")
PATH_FLAGS = ("-I", "-isystem", "-idirafter", "-iquote", "-cxx-isystem", "-c-isystem", "-iwithsysroot", "-L", "-B")
SEPARATE_FLAGS = ("-I", "-isystem", "-idirafter", "-iquote", "-cxx-isystem", "-c-isystem", "-iwithsysroot", "-L", "-B",
                  "--sysroot", "--gcc-install-dir")
# Flags whose joined spelling is FLAG=PATH.
EQUALS_FLAGS = ("--sysroot", "--gcc-install-dir")
# Bare absolute operands that name a static archive, shared library, or object file on a compile or link line.
LIBRARY_OPERAND_RE = re.compile(r"^/.*\.(?:a|o|obj|so(?:\.\d+)*)$")
# System include flags that name a directory directly (explicit include directories of the compile command).
INCLUDE_DIR_FLAGS = ("-I", "-isystem", "-idirafter", "-iquote", "-cxx-isystem", "-c-isystem")
# -iwithsysroot takes a path relative to the sysroot, so it is checked only by the explicit sysroot-include rule.
SYSROOT_RELATIVE_FLAG = "-iwithsysroot"


def is_inside(path: str, root: str) -> bool:
    """True when path (already normalized) equals root or lies beneath it."""
    return path == root or path.startswith(root + os.sep)


def allowed(path: str, roots: list[str]) -> bool:
    """True when path lies under one of the allowed roots."""
    return any(is_inside(path, root) for root in roots)


def normalize(path: str, base: str) -> str:
    """Absolute form of path with symlinks resolved; relative paths are joined with base.

    Resolving symlinks keeps a link inside the source or build tree that points at host headers from passing as inside.
    """
    joined = path if os.path.isabs(path) else os.path.join(base, path)
    return os.path.normpath(os.path.realpath(joined))


def unwrap_linker_forwards(tokens: list[str]) -> list[str]:
    """Tokens with compiler-driver linker forwarding removed: -Wl,a,b becomes a b and -Xlinker X becomes X."""
    unwrapped: list[str] = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok.startswith("-Wl,"):
            unwrapped.extend(part for part in tok[len("-Wl,"):].split(",") if part)
        elif tok == "-Xlinker" and i + 1 < len(tokens):
            unwrapped.append(tokens[i + 1])
            i += 1
        else:
            unwrapped.append(tok)
        i += 1
    return unwrapped


def flag_arguments(tokens: list[str]) -> list[tuple[str, str]]:
    """(flag, value) pairs of the path flags this check covers (joined and separate spellings)."""
    tokens = unwrap_linker_forwards(tokens)
    pairs: list[tuple[str, str]] = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        equals_flag = next((flag for flag in EQUALS_FLAGS if tok.startswith(flag + "=")), None)
        if equals_flag is not None:
            pairs.append((equals_flag, tok[len(equals_flag) + 1:]))
        elif tok in SEPARATE_FLAGS and i + 1 < len(tokens):
            pairs.append((tok, tokens[i + 1]))
            i += 1
        else:
            for flag in PATH_FLAGS:
                if tok.startswith(flag) and len(tok) > len(flag):
                    pairs.append((flag, tok[len(flag):]))
                    break
        i += 1
    return pairs


def path_arguments(tokens: list[str]) -> list[str]:
    """Path values checked against the allowed roots.

    Covers flag values (-iwithsysroot is excluded: its value is sysroot-relative) and bare absolute library or object
    operands. A static host archive leaves no DT_NEEDED entry for the ELF gate, so it is checked here.
    """
    values = [value for flag, value in flag_arguments(tokens) if flag != SYSROOT_RELATIVE_FLAG]
    values += [tok for tok in unwrap_linker_forwards(tokens) if LIBRARY_OPERAND_RE.match(tok)]
    return values


def check_compile_commands(build_dir: str, roots: list[str]) -> list[str]:
    """Flags in compile_commands.json whose paths fall outside the allowed roots."""
    path = os.path.join(build_dir, "compile_commands.json")
    try:
        with open(path, encoding="utf-8") as fh:
            entries = json.load(fh)
    except (OSError, json.JSONDecodeError) as exc:
        raise SystemExit(f"check-host-leakage: cannot read {path}: {exc}") from exc
    problems: list[str] = []
    for entry in entries:
        base = entry.get("directory", build_dir)
        command = entry.get("command") or " ".join(entry.get("arguments", []))
        for value in path_arguments(shlex.split(command)):
            resolved = normalize(value, base)
            if not allowed(resolved, roots):
                problems.append(f"compile_commands.json {entry.get('file', '?')}: {resolved}")
    return problems


def check_build_ninja(build_dir: str, roots: list[str]) -> list[str]:
    """Flags in build.ninja (compile and link lines) whose paths fall outside the allowed roots."""
    path = os.path.join(build_dir, "build.ninja")
    if not os.path.isfile(path):
        return [f"build.ninja missing in {build_dir}"]
    problems: list[str] = []
    seen: set[str] = set()
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            for value in path_arguments(line.split()):
                if "$" in value:
                    continue
                resolved = normalize(value, build_dir)
                if resolved in seen:
                    continue
                seen.add(resolved)
                if not allowed(resolved, roots):
                    problems.append(f"build.ninja: {resolved}")
    return problems


def check_explicit_sysroot_include(build_dir: str, sysroot: str) -> list[str]:
    """Compile commands that name the sysroot's own usr/include explicitly, in any spelling that resolves to it.

    An explicit system include of the sysroot breaks libstdc++'s #include_next. Only compile_commands.json
    is checked: that is where every compile flag is recorded.
    """
    path = os.path.join(build_dir, "compile_commands.json")
    try:
        with open(path, encoding="utf-8") as fh:
            entries = json.load(fh)
    except (OSError, json.JSONDecodeError) as exc:
        raise SystemExit(f"check-host-leakage: cannot read {path}: {exc}") from exc
    root = os.path.realpath(sysroot)
    forbidden = os.path.realpath(os.path.join(root, "usr", "include"))
    problems: list[str] = []
    for entry in entries:
        base = entry.get("directory", build_dir)
        command = entry.get("command") or " ".join(entry.get("arguments", []))
        for flag, value in flag_arguments(shlex.split(command)):
            if flag in INCLUDE_DIR_FLAGS:
                resolved = os.path.normpath(os.path.realpath(normalize(value, base)))
            elif flag == SYSROOT_RELATIVE_FLAG:
                resolved = os.path.normpath(os.path.realpath(os.path.join(root, value.lstrip("/"))))
                if not is_inside(resolved, root):
                    problems.append(f"compile_commands.json {entry.get('file', '?')}: -iwithsysroot {value} escapes "
                                    f"the sysroot to {resolved}")
                    continue
            else:
                continue
            if resolved == forbidden:
                problems.append(f"compile_commands.json {entry.get('file', '?')}: explicit sysroot system include "
                                f"{value} (breaks libstdc++ include_next)")
    return problems


def portable_flags(sysroot: str, gcc_dir: str) -> list[str]:
    """Compiler flags the portable toolchain adds to every compile and link."""
    return [f"--sysroot={sysroot}", f"--gcc-install-dir={gcc_dir}"]


def check_search_list(cxx: str, sysroot: str, gcc_dir: str, roots: list[str]) -> list[str]:
    """Directories in the compiler's C++ #include search list that fall outside the allowed roots."""
    cmd = [cxx, *portable_flags(sysroot, gcc_dir), "-std=c++23", "-v", "-E", "-x", "c++", os.devnull]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise SystemExit(f"check-host-leakage: compiler probe failed: {proc.stderr.strip()}")
    problems: list[str] = []
    inside = False
    for line in proc.stderr.splitlines():
        if line.startswith("#include <...> search starts here:"):
            inside = True
            continue
        if line.startswith("End of search list."):
            break
        if inside:
            directory = line.strip().removesuffix(" (framework directory)")
            resolved = os.path.normpath(os.path.realpath(directory))
            if not allowed(resolved, roots):
                problems.append(f"C++ include search directory: {resolved}")
    if not inside:
        raise SystemExit("check-host-leakage: compiler did not print an include search list")
    return problems


def check_runtime_files(cxx: str, sysroot: str, gcc_dir: str) -> list[str]:
    """Startup files and runtime libraries that must resolve inside the sysroot."""
    problems: list[str] = []
    for name in RUNTIME_FILES:
        cmd = [cxx, *portable_flags(sysroot, gcc_dir), f"-print-file-name={name}"]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
        resolved = proc.stdout.strip()
        if proc.returncode != 0 or not os.path.isabs(resolved):
            problems.append(f"{name}: not found in the sysroot (compiler returned {resolved!r})")
            continue
        real = os.path.normpath(os.path.realpath(resolved))
        if not is_inside(real, os.path.normpath(os.path.realpath(sysroot))):
            problems.append(f"{name}: resolves outside the sysroot to {real}")
    return problems


def find_gcc_dir(sysroot: str) -> str:
    """The GCC installation directory inside the sysroot: GCC_RELEASE_DIR of the sysroot acquisition tool."""
    gcc_dir = os.path.join(sysroot, GCC_RELEASE_DIR)
    if not os.path.isdir(gcc_dir):
        raise SystemExit(f"check-host-leakage: no GCC installation directory {gcc_dir}")
    return gcc_dir


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build-dir", required=True, help="portable build tree (contains compile_commands.json)")
    parser.add_argument("--sysroot", required=True, help="pinned sysroot root (the cache entry's root directory)")
    parser.add_argument("--cxx", required=True, help="portable clang++ path")
    parser.add_argument("--source-dir", default=os.path.normpath(os.path.join(os.path.dirname(__file__), "..", "..")),
                        help="Linux source tree (default: the tree containing this script)")
    args = parser.parse_args(argv)

    build_dir = os.path.normpath(os.path.realpath(args.build_dir))
    sysroot = os.path.normpath(os.path.realpath(args.sysroot))
    source_dir = os.path.normpath(os.path.realpath(args.source_dir))
    if not os.path.isdir(sysroot):
        print(f"check-host-leakage: sysroot {sysroot} is not a directory", file=sys.stderr)
        return 2
    resource = subprocess.run([args.cxx, "-print-resource-dir"], capture_output=True, text=True, check=False)
    if resource.returncode != 0:
        print("check-host-leakage: cannot query the compiler resource directory", file=sys.stderr)
        return 2
    roots = [sysroot, source_dir, build_dir, os.path.normpath(os.path.realpath(resource.stdout.strip()))]
    gcc_dir = find_gcc_dir(sysroot)

    problems: list[str] = []
    problems += check_compile_commands(build_dir, roots)
    problems += check_build_ninja(build_dir, roots)
    problems += check_explicit_sysroot_include(build_dir, sysroot)
    problems += check_search_list(args.cxx, sysroot, gcc_dir, roots)
    problems += check_runtime_files(args.cxx, sysroot, gcc_dir)

    if problems:
        print(f"check-host-leakage: {len(problems)} host reference(s) outside the sysroot:")
        for problem in problems:
            print(f"  {problem}")
        return 1
    print(f"check-host-leakage: clean ({build_dir})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
