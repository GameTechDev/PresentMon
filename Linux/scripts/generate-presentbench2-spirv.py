#!/usr/bin/env python3
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT
"""Regenerate PresentBench2 CubeShadersSpirv.h from CubeShaders.h GLSL."""

from __future__ import annotations

import argparse
import hashlib
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from shutil import which

_GLSL_PATTERN = re.compile(
    r'inline constexpr const char\* (?P<name>kGlslVert|kGlslFrag) = R"\((?P<body>.*?)\)";',
    re.DOTALL,
)


def find_compiler(glslc: Path | None, glslang: Path | None) -> tuple[str, Path]:
    if glslc is not None:
        if not glslc.is_file():
            raise RuntimeError(f"glslc not found: {glslc}")
        return "glslc", glslc
    if glslang is not None:
        if not glslang.is_file():
            raise RuntimeError(f"glslangValidator not found: {glslang}")
        return "glslang", glslang
    found_glslc = which("glslc")
    if found_glslc:
        return "glslc", Path(found_glslc)
    found_glslang = which("glslangValidator")
    if found_glslang:
        return "glslang", Path(found_glslang)
    raise RuntimeError("Neither glslc nor glslangValidator found on PATH")


def extract_glsl(cube_shaders: Path) -> dict[str, str]:
    text = cube_shaders.read_text(encoding="utf-8")
    matches = {m.group("name"): m.group("body") for m in _GLSL_PATTERN.finditer(text)}
    missing = [name for name in ("kGlslVert", "kGlslFrag") if name not in matches]
    if missing:
        raise RuntimeError(f"Could not extract GLSL from {cube_shaders}: missing {', '.join(missing)}")
    return matches


def compile_shader(kind: str, compiler: Path, stage: str, source: str, out_spv: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="pb2-spirv-") as temp_dir:
        src = Path(temp_dir) / f"cube.{stage}"
        src.write_text(source, encoding="ascii", newline="\n")
        if kind == "glslc":
            cmd = [str(compiler), f"-fshader-stage={stage}", str(src), "-o", str(out_spv)]
        else:
            stage_flag = "vert" if stage == "vert" else "frag"
            cmd = [str(compiler), "-V", "-S", stage_flag, str(src), "-o", str(out_spv)]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(f"shader compile failed ({stage}): {proc.stderr or proc.stdout}")


def emit_array(name: str, spv: Path) -> str:
    data = spv.read_bytes()
    if len(data) % 4 != 0:
        raise RuntimeError(f"SPIR-V size is not a multiple of 4: {spv}")
    words = struct.unpack("<" + ("I" * (len(data) // 4)), data)
    lines = [f"\tinline constexpr uint32_t {name}[] = {{"]
    row: list[str] = []
    for index, word in enumerate(words):
        row.append(f"0x{word:08x}u")
        if len(row) == 8 or index == len(words) - 1:
            suffix = "," if index != len(words) - 1 else ""
            lines.append("\t\t" + ", ".join(row) + suffix)
            row = []
    lines.append("\t};")
    lines.append(f"\tinline constexpr size_t {name}Count = sizeof({name}) / sizeof({name}[0]);")
    return "\n".join(lines)


def generate(repo: Path, kind: str | None, compiler: Path | None, check: bool) -> Path:
    cube_shaders = (
        repo
        / "PresentMon"
        / "tools"
        / "PresentBench2"
        / "include"
        / "PresentBench2"
        / "scene"
        / "CubeShaders.h"
    )
    out_header = (
        repo
        / "PresentMon"
        / "tools"
        / "PresentBench2"
        / "include"
        / "PresentBench2"
        / "scene"
        / "CubeShadersSpirv.h"
    )
    sources = extract_glsl(cube_shaders)
    source_digest = hashlib.sha256(
        (sources["kGlslVert"] + "\0" + sources["kGlslFrag"]).encode("ascii")
    ).hexdigest()
    if check:
        if not out_header.is_file():
            raise RuntimeError(f"Generated SPIR-V header is missing: {out_header}")
        existing = out_header.read_text(encoding="utf-8")
        marker = f"// Source SHA256: {source_digest}\n"
        if marker not in existing:
            raise RuntimeError(
                f"{out_header} is stale; run scripts/generate-presentbench2-spirv.py"
            )
        return out_header
    if kind is None or compiler is None:
        raise RuntimeError("A shader compiler is required when generating SPIR-V")

    with tempfile.TemporaryDirectory(prefix="pb2-spirv-out-") as temp_dir:
        vert_spv = Path(temp_dir) / "cube.vert.spv"
        frag_spv = Path(temp_dir) / "cube.frag.spv"
        compile_shader(kind, compiler, "vert", sources["kGlslVert"], vert_spv)
        compile_shader(kind, compiler, "frag", sources["kGlslFrag"], frag_spv)
        body = "\n\n".join([emit_array("kSpirvVert", vert_spv), emit_array("kSpirvFrag", frag_spv)])
    header = (
        "// Copyright (C) 2026 Intel Corporation\n"
        "// SPDX-License-Identifier: MIT\n"
        "// Generated SPIR-V for PresentBench2 Vulkan cube shaders.\n"
        "// Source GLSL: CubeShaders.h (kGlslVert / kGlslFrag). Regenerate with:\n"
        "//   python3 scripts/generate-presentbench2-spirv.py\n"
        f"// Source SHA256: {source_digest}\n"
        "#pragma once\n"
        "#include <cstddef>\n"
        "#include <cstdint>\n"
        "\n"
        "namespace pmon::lin::pb2::shaders\n"
        "{\n"
        f"{body}\n"
        "}\n"
    )
    out_header.write_text(header, encoding="utf-8", newline="\n")
    return out_header


def main() -> int:
    parser = argparse.ArgumentParser(description="Regenerate PresentBench2 CubeShadersSpirv.h")
    parser.add_argument("--glslc", type=Path, default=None)
    parser.add_argument("--glslang", type=Path, default=None)
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parents[1],
        help="PresentMon-Linux repository root",
    )
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    try:
        if args.check:
            kind, compiler = None, None
        else:
            kind, compiler = find_compiler(
                args.glslc.resolve() if args.glslc else None,
                args.glslang.resolve() if args.glslang else None,
            )
        out = generate(args.repo_root.resolve(), kind, compiler, check=args.check)
        print(f"{'Checked' if args.check else 'Wrote'} {out}")
        return 0
    except Exception as error:  # noqa: BLE001
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
