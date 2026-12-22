#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Portable release gate: verify that ELF outputs only need what the pinned glibc baseline provides.

CLI: check-glibc-compat.py [--manifest PATH] [--layer-exports PATH] [--recursive] PATH...

Each PATH is a file or a directory. Directories are scanned for regular files that start with the ELF magic
(non-recursive unless --recursive). Non-ELF files are ignored. ELF relocatable objects (ET_REL) are ignored too, since
they are never deployed. Rules (every violation is printed before the exit):

  ceiling        a GLIBC_x.y[.z] version requirement above the manifest glibc-baseline, or GLIBC_PRIVATE
  cxx-runtime    DT_NEEDED libstdc++.so* or libgcc_s.so*, or a GLIBCXX_, CXXABI_, or GCC_ version requirement
  needed         a DT_NEEDED library outside the allowlist of its tier (layer or executable, see needed_allowlist)
  layer-surface libpmon_vulkan_layer.so defines a global or weak default-visibility symbol that the export list omits
  unsupported    not an ELF64 little-endian x86-64 object

Output: `FAIL <file>: <rule>: <detail>` lines and exit 1, or `OK n files` and exit 0.

Only the section-header view is used (SHT_DYNAMIC, SHT_DYNSYM, SHT_GNU_versym, SHT_GNU_verneed). The reader never executes
or loads the file. Limits: it does not check RUNPATH or RPATH, and it cannot see objects that a program loads only with
dlopen; the runtime test (run-old-glibc-runtime-test.py) covers the loaded-object side.
"""

from __future__ import annotations

import argparse
import os
import re
import struct
import sys

import sysroot_manifest

ELF_MAGIC = b"\x7fELF"
ET_REL = 1
EM_X86_64 = 62
SHT_DYNSYM = 11
SHT_DYNAMIC = 6
SHT_GNU_VERSYM = 0x6FFFFFFF
SHT_GNU_VERNEED = 0x6FFFFFFE
DT_NEEDED = 1
SHN_UNDEF = 0
STB_GLOBAL = 1
STB_WEAK = 2
STB_GNU_UNIQUE = 10
STV_DEFAULT = 0
STV_PROTECTED = 3
# Bindings and visibilities that let another object bind to a defined symbol (layer export surface).
EXPORT_BINDINGS = frozenset({STB_GLOBAL, STB_WEAK, STB_GNU_UNIQUE})
EXPORT_VISIBILITIES = frozenset({STV_DEFAULT, STV_PROTECTED})
VERSYM_MASK = 0x7FFF
LAYER_BASENAME = "libpmon_vulkan_layer.so"
GLIBC_LIBS = frozenset({
    "libc.so.6",
    "libm.so.6",
    "libdl.so.2",
    "libpthread.so.0",
    "librt.so.1",
    "ld-linux-x86-64.so.2",
})
# The layer runs inside arbitrary game processes: it may need only glibc and the Vulkan loader.
LAYER_NEEDED_ALLOWLIST = GLIBC_LIBS | {"libvulkan.so.1"}
# Executables may additionally need the windowing client libraries.
EXECUTABLE_NEEDED_ALLOWLIST = LAYER_NEEDED_ALLOWLIST | {"libwayland-client.so.0", "libxcb.so.1"}


def is_layer(path: str) -> bool:
    """True when the file is the Vulkan layer, by its own name or by the name of the file a symlink resolves to.

    Files are de-duplicated by real path, so the kept path may be an alias such as a-layer-alias.so; judging only the
    kept name would give the layer the executable rules.
    """
    return LAYER_BASENAME in (os.path.basename(path), os.path.basename(os.path.realpath(path)))


def needed_allowlist(path: str) -> tuple[frozenset[str], str]:
    """Allowed DT_NEEDED set and its tier name for one file: the layer is identified by its basename."""
    if is_layer(path):
        return LAYER_NEEDED_ALLOWLIST, "layer"
    return EXECUTABLE_NEEDED_ALLOWLIST, "executable"


CXX_RUNTIME_LIBS = ("libstdc++.so", "libgcc_s.so")
CXX_VERSION_PREFIXES = ("GLIBCXX_", "CXXABI_", "GCC_")
GLIBC_VERSION_RE = re.compile(r"^GLIBC_(\d+)\.(\d+)(?:\.(\d+))?$")
DEFAULT_MANIFEST = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "sysroot.manifest"))
DEFAULT_LAYER_EXPORTS = os.path.normpath(os.path.join(
    os.path.dirname(os.path.abspath(__file__)), "..", "..", "PresentMon", "shared", "VulkanLayer", "layer-exports.map"))


class ElfError(Exception):
    """The file is ELF but not one this gate can read (reported as an unsupported violation)."""


class Section:
    """One section header: name, type, offset, size, link, entsize."""

    def __init__(self, name: int, sh_type: int, offset: int, size: int, link: int, entsize: int) -> None:
        self.name = name
        self.sh_type = sh_type
        self.offset = offset
        self.size = size
        self.link = link
        self.entsize = entsize


def _cstr(blob: bytes, offset: int) -> str:
    """Null-terminated string at offset in a string table blob."""
    end = blob.find(b"\0", offset)
    if end < 0:
        raise ElfError(f"unterminated string at offset {offset}")
    return blob[offset:end].decode("ascii", errors="replace")


def parse_elf(data: bytes) -> dict:
    """Parse the parts the gate needs. Returns a dict with etype, needed, versions, symbols, and versym lists."""
    if len(data) < 64 or data[:4] != ELF_MAGIC:
        raise ElfError("not an ELF file")
    if data[4] != 2 or data[5] != 1:
        raise ElfError("only ELF64 little-endian objects are supported")
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    if e_machine != EM_X86_64:
        raise ElfError(f"machine {e_machine} is not x86-64")
    shoff, = struct.unpack_from("<Q", data, 40)
    shentsize, shnum = struct.unpack_from("<HH", data, 58)
    if shnum == 0 and shentsize == 64 and shoff != 0 and shoff + 64 <= len(data):
        # Extended section numbering: e_shnum is 0 and the real count is the size field of section header 0. Reading
        # e_shnum alone would see no sections and pass a dynamic ELF as dependency-free.
        shnum, = struct.unpack_from("<Q", data, shoff + 32)
        if shnum == 0 or shnum > len(data) // 64:
            raise ElfError("extended section count is zero or larger than the file")
    if shentsize != 64 or shoff == 0 or shoff + shnum * 64 > len(data):
        raise ElfError("section header table is missing or truncated")
    sections: list[Section] = []
    for i in range(shnum):
        fields = struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * 64)
        sections.append(Section(fields[0], fields[1], fields[4], fields[5], fields[6], fields[9]))

    def blob(index: int) -> bytes:
        sec = sections[index]
        if sec.offset + sec.size > len(data):
            raise ElfError("section extends past end of file")
        return data[sec.offset:sec.offset + sec.size]

    dynsym_index = next((i for i, s in enumerate(sections) if s.sh_type == SHT_DYNSYM), None)
    if dynsym_index is None:
        # A dynamic ELF always has SHT_DYNSYM. Dependencies or version needs without one are an inconsistent file; reading
        # it as dependency-free would hide libstdc++ or a newer glibc requirement.
        if any(s.sh_type in (SHT_DYNAMIC, SHT_GNU_VERNEED) for s in sections):
            raise ElfError("dynamic dependency or version-need sections present without SHT_DYNSYM")
        return {"etype": e_type, "needed": [], "versions": {}, "symbols": [], "versym": [], "dynamic": False}
    dynstr = blob(sections[dynsym_index].link)
    dynsym = blob(dynsym_index)

    needed: list[str] = []
    dynamic_index = next((i for i, s in enumerate(sections) if s.sh_type == SHT_DYNAMIC), None)
    if dynamic_index is not None:
        dyn_blob = blob(dynamic_index)
        dyn_strtab = blob(sections[dynamic_index].link)
        for off in range(0, len(dyn_blob) - 15, 16):
            tag, val = struct.unpack_from("<qQ", dyn_blob, off)
            if tag == 0:
                break
            if tag == DT_NEEDED:
                needed.append(_cstr(dyn_strtab, val))

    versions: dict[int, tuple[str, str]] = {}
    verneed_index = next((i for i, s in enumerate(sections) if s.sh_type == SHT_GNU_VERNEED), None)
    if verneed_index is not None:
        vr = blob(verneed_index)
        vr_strtab = blob(sections[verneed_index].link)
        pos = 0
        while pos + 16 <= len(vr):
            _ver, cnt, vn_file, aux, nxt = struct.unpack_from("<HHIII", vr, pos)
            file_name = _cstr(vr_strtab, vn_file)
            apos = pos + aux
            for _a in range(cnt):
                _hash, _flags, other, name, anext = struct.unpack_from("<IHHII", vr, apos)
                versions[other] = (file_name, _cstr(vr_strtab, name))
                if anext == 0:
                    break
                apos += anext
            if nxt == 0:
                break
            pos += nxt

    versym: list[int] = []
    versym_index = next((i for i, s in enumerate(sections) if s.sh_type == SHT_GNU_VERSYM), None)
    if versym_index is not None:
        vs = blob(versym_index)
        versym = [struct.unpack_from("<H", vs, o)[0] for o in range(0, len(vs) - 1, 2)]

    symbols: list[dict] = []
    for off in range(0, len(dynsym) - 23, 24):
        st_name, st_info, st_other, st_shndx = struct.unpack_from("<IBBH", dynsym, off)
        symbols.append({
            "name": _cstr(dynstr, st_name) if st_name else "",
            "bind": st_info >> 4,
            "visibility": st_other & 3,
            "defined": st_shndx != SHN_UNDEF,
        })
    return {"etype": e_type, "needed": needed, "versions": versions, "symbols": symbols, "versym": versym,
            "dynamic": True}


def load_export_list(path: str) -> set[str]:
    """Names in the global: section of a GNU ld version script."""
    with open(path, encoding="ascii") as fh:
        text = fh.read()
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    match = re.search(r"global\s*:(.*?)local\s*:", text, flags=re.S)
    if not match:
        raise SystemExit(f"check-glibc-compat: no global: section in {path}")
    names = set()
    for item in match.group(1).split(";"):
        item = item.strip()
        if item:
            names.add(item)
    names.discard("*")
    return names


def check_file(path: str, data: bytes, baseline: str, exports: set[str]) -> tuple[list[str], bool]:
    """Violations for one ELF file. Returns (lines, checked). Non-ELF and ET_REL files return ([], False)."""
    if data[:4] != ELF_MAGIC:
        return [], False
    try:
        info = parse_elf(data)
    except ElfError as exc:
        return [f"FAIL {path}: unsupported: {exc}"], True
    if info["etype"] == ET_REL:
        return [], False
    problems: list[str] = []
    # Three components, patch 0 when omitted: a requirement GLIBC_2.35.1 is above the 2.35 baseline.
    baseline_parts = [int(x) for x in baseline.split(".")]
    base_version = tuple(baseline_parts + [0] * (3 - len(baseline_parts)))

    allowed, tier = needed_allowlist(path)
    for lib in info["needed"]:
        if lib.startswith(CXX_RUNTIME_LIBS):
            problems.append(f"FAIL {path}: cxx-runtime: DT_NEEDED {lib}")
        elif lib not in allowed:
            problems.append(f"FAIL {path}: needed: DT_NEEDED {lib} is not in the {tier} allowlist")

    # Symbols that reference each version index (for the report). Index 0 and 1 are local and global.
    referencing: dict[int, list[str]] = {}
    for idx, sym in enumerate(info["symbols"]):
        if idx >= len(info["versym"]) or sym["defined"] or not sym["name"]:
            continue
        ver_index = info["versym"][idx] & VERSYM_MASK
        if ver_index >= 2:
            referencing.setdefault(ver_index, []).append(sym["name"])

    for ver_index, (file_name, version) in sorted(info["versions"].items()):
        symbols = ", ".join(sorted(set(referencing.get(ver_index, [])))) or "-"
        where = f"symbol {symbols} needs {version} from {file_name}"
        if version == "GLIBC_PRIVATE":
            problems.append(f"FAIL {path}: ceiling: {where} (GLIBC_PRIVATE is not allowed)")
            continue
        if version.startswith(CXX_VERSION_PREFIXES):
            problems.append(f"FAIL {path}: cxx-runtime: {where}")
            continue
        match = GLIBC_VERSION_RE.match(version)
        if match:
            required = (int(match.group(1)), int(match.group(2)), int(match.group(3) or 0))
            if required > base_version:
                problems.append(f"FAIL {path}: ceiling: {where} (above glibc-baseline {baseline})")
        elif version.startswith("GLIBC_"):
            # Non-numeric names such as GLIBC_ABI_DT_RELR (from -z pack-relative-relocs) are newer than the baseline.
            problems.append(f"FAIL {path}: ceiling: {where} (unrecognized GLIBC_ version name)")

    if is_layer(path):
        for sym in info["symbols"]:
            if not sym["name"] or not sym["defined"]:
                continue
            if sym["bind"] not in EXPORT_BINDINGS or sym["visibility"] not in EXPORT_VISIBILITIES:
                continue
            if sym["name"] not in exports:
                problems.append(
                    f"FAIL {path}: layer-surface: exports {sym['name']} (bind {sym['bind']}, visibility "
                    f"{sym['visibility']}; not in the layer export list)")
    return problems, True


def collect_files(paths: list[str], recursive: bool) -> list[str]:
    """Files named on the command line plus ELF candidates found under directories."""
    found: list[str] = []
    for root in paths:
        if os.path.isdir(root):
            if recursive:
                for dirpath, _dirs, files in os.walk(root):
                    for name in sorted(files):
                        found.append(os.path.join(dirpath, name))
            else:
                for entry in sorted(os.scandir(root), key=lambda e: e.name):
                    if entry.is_file(follow_symlinks=True):
                        found.append(entry.path)
        elif os.path.isfile(root):
            found.append(root)
        else:
            raise SystemExit(f"check-glibc-compat: no such file or directory: {root}")
    unique: list[str] = []
    seen: set[str] = set()
    for path in found:
        real = os.path.realpath(path)
        if real not in seen:
            seen.add(real)
            unique.append(path)
    return unique


def run(paths: list[str], manifest: str, layer_exports: str, recursive: bool) -> int:
    """Run the gate. Returns the process exit status."""
    baseline = sysroot_manifest.load(manifest).header["glibc-baseline"]
    exports = load_export_list(layer_exports)
    violations: list[str] = []
    checked = 0
    for path in collect_files(paths, recursive):
        with open(path, "rb") as fh:
            data = fh.read()
        lines, is_checked = check_file(path, data, baseline, exports)
        violations.extend(lines)
        if is_checked:
            checked += 1
    for line in violations:
        print(line)
    if violations:
        print(f"check-glibc-compat: {len(violations)} violation(s) against glibc {baseline}")
        return 1
    print(f"OK {checked} files (glibc ceiling {baseline})")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Check ELF outputs against the pinned glibc baseline.")
    parser.add_argument("--manifest", default=DEFAULT_MANIFEST, help="sysroot manifest (glibc-baseline header)")
    parser.add_argument("--layer-exports", default=DEFAULT_LAYER_EXPORTS, help="layer export list (ld version script)")
    parser.add_argument("--recursive", action="store_true", help="scan directories recursively")
    parser.add_argument("paths", nargs="+", help="files or directories to check")
    args = parser.parse_args(argv)
    try:
        return run(args.paths, args.manifest, args.layer_exports, args.recursive)
    except (sysroot_manifest.ManifestError, OSError) as exc:
        print(f"check-glibc-compat: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
