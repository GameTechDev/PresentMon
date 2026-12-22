# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

"""Synthetic ELF64 shared-object builder for the glibc gate tests (stdlib only, ASCII only).

The builder writes just the structures scripts/portable/check-glibc-compat.py reads: section headers, .dynstr, .dynsym,
.gnu.version, .gnu.version_r, .dynamic (DT_NEEDED), and .shstrtab. The output is not loadable; it exists only to be
parsed.
"""

from __future__ import annotations

import struct

EM_X86_64 = 62
ET_DYN = 3
ET_REL = 1
BIND = {"local": 0, "global": 1, "weak": 2, "unique": 10}
VISIBILITY = {"default": 0, "hidden": 2, "protected": 3}


class _StrTab:
    """String table builder: offset 0 is the empty string."""

    def __init__(self) -> None:
        self.data = bytearray(b"\0")
        self.offsets: dict[str, int] = {"": 0}

    def add(self, text: str) -> int:
        if text not in self.offsets:
            self.offsets[text] = len(self.data)
            self.data += text.encode("ascii") + b"\0"
        return self.offsets[text]


def _align(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


def build_elf(*, needed: tuple[str, ...] = (), verneed: dict[str, list[str]] | None = None,
              undefined: tuple[tuple[str, tuple[str, str] | None], ...] = (),
              defined: tuple[tuple[str, str, str], ...] = (), etype: int = ET_DYN, machine: int = EM_X86_64,
              elfclass: int = 2) -> bytes:
    """Build one ELF64 little-endian object.

    needed: DT_NEEDED library names.
    verneed: {library: [version, ...]} version requirements; version indexes start at 2 in declaration order.
    undefined: (symbol, (library, version) or None) undefined dynamic symbols; the pair names the requirement.
    defined: (symbol, bind, visibility) defined dynamic symbols; bind is local, global, or weak; visibility is default or
             hidden.
    """
    verneed = verneed or {}
    dynstr = _StrTab()
    for lib in needed:
        dynstr.add(lib)
    version_index: dict[tuple[str, str], int] = {}
    next_index = 2
    for lib, versions in verneed.items():
        dynstr.add(lib)
        for version in versions:
            dynstr.add(version)
            version_index[(lib, version)] = next_index
            next_index += 1

    symbols = bytearray(24)  # index 0: the null symbol
    versym = bytearray(struct.pack("<H", 0))
    for name, requirement in undefined:
        dynstr.add(name)
        symbols += struct.pack("<IBBHQQ", dynstr.offsets[name], (1 << 4) | 2, 0, 0, 0, 0)
        if requirement is None:
            versym += struct.pack("<H", 1)
        else:
            versym += struct.pack("<H", version_index[requirement])
    for name, bind, visibility in defined:
        dynstr.add(name)
        symbols += struct.pack("<IBBHQQ", dynstr.offsets[name], (BIND[bind] << 4) | 2, VISIBILITY[visibility], 5,
                               0x1000, 8)
        versym += struct.pack("<H", 1)

    verneed_blob = bytearray()
    files = list(verneed.items())
    for file_pos, (lib, versions) in enumerate(files):
        last_file = file_pos == len(files) - 1
        header_size = 16
        next_offset = 0 if last_file else header_size + 16 * len(versions)
        verneed_blob += struct.pack("<HHIII", 1, len(versions), dynstr.offsets[lib], header_size, next_offset)
        for ver_pos, version in enumerate(versions):
            last_aux = ver_pos == len(versions) - 1
            aux_next = 0 if last_aux else 16
            verneed_blob += struct.pack("<IHHII", 0, 0, version_index[(lib, version)], dynstr.offsets[version],
                                        aux_next)

    dynamic = bytearray()
    for lib in needed:
        dynamic += struct.pack("<qQ", 1, dynstr.offsets[lib])
    dynamic += struct.pack("<qQ", 0, 0)

    names = _StrTab()
    section_names = {n: names.add(n) for n in (".dynstr", ".dynsym", ".gnu.version", ".gnu.version_r", ".dynamic",
                                               ".shstrtab")}
    # (name, type, link, info, entsize, data)
    sections = [
        (0, 0, 0, 0, 0, b""),
        (section_names[".dynstr"], 3, 0, 0, 0, bytes(dynstr.data)),
        (section_names[".dynsym"], 11, 1, 1, 24, bytes(symbols)),
        (section_names[".gnu.version"], 0x6FFFFFFF, 2, 0, 2, bytes(versym)),
        (section_names[".gnu.version_r"], 0x6FFFFFFE, 1, len(files), 0, bytes(verneed_blob)),
        (section_names[".dynamic"], 6, 1, 0, 16, bytes(dynamic)),
    ]
    shstr_index = len(sections)
    sections.append((section_names[".shstrtab"], 3, 0, 0, 0, b""))
    shstrtab = bytes(names.data)
    sections[shstr_index] = (section_names[".shstrtab"], 3, 0, 0, 0, shstrtab)

    body = bytearray()
    placed: list[tuple[int, int]] = []
    for _name, _type, _link, _info, _entsize, data in sections:
        offset = _align(64 + len(body), 8)
        body += b"\0" * (offset - 64 - len(body))
        placed.append((offset, len(data)))
        body += data
    shoff = _align(64 + len(body), 8)
    body += b"\0" * (shoff - 64 - len(body))

    headers = bytearray()
    for (name, sh_type, link, info, entsize, _data), (offset, size) in zip(sections, placed):
        align = 8 if sh_type else 0
        headers += struct.pack("<IIQQQQIIQQ", name, sh_type, 0, 0, offset, size, link, info, align, entsize)

    ident = b"\x7fELF" + bytes([elfclass, 1, 1, 0]) + b"\0" * 8
    header = ident + struct.pack("<HHIQQQIHHHHHH", etype, machine, 1, 0, 0, shoff, 0, 64, 0, 0, 64, len(sections),
                                 shstr_index)
    return bytes(header) + bytes(body) + bytes(headers)
