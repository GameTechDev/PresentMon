# Proposal

## Why

A third review pass found four more gaps. A dynamic ELF whose dynamic symbol table was removed passes the
glibc gate as if it were static. A pkg-config file can point outside the sysroot through variable expansion and pass
the self-containment check. The installer reads `minGlibc` from nested JSON and accepts a trailing comma. A space in
the sysroot or compiler path silently splits compiler flags.

## What Changes

- The glibc gate rejects an ELF that has dynamic or version-need sections but no dynamic symbol table.
- The sysroot self-containment check expands pkg-config variables (including `${pcfiledir}`) and requires the result
  to stay inside the sysroot.
- The installer reads only the top-level `minGlibc` member of `BUILD_INFO.json` and rejects a trailing comma.
- The portable configure fails with a clear message when the sysroot or compiler directory contains whitespace.

## Capabilities

### New Capabilities

### Modified Capabilities
- `release/glibc-compat-gate`: a dynamic ELF without a dynamic symbol table is malformed, not static.
- `toolchain/portable-sysroot`: pkg-config values are checked after variable expansion.
- `release/platform-baseline`: the baseline must be a top-level member; a trailing comma is damaged metadata.
- `toolchain/portable-preset`: whitespace in toolchain paths fails configure with a diagnostic.

## Impact

- `scripts/portable/check-glibc-compat.py`, `scripts/portable/sysroot.py`, `scripts/package/install.sh`,
  `cmake/PmonPortableToolchain.cmake`.
- Tests: `tests/glibc_gate_test.py`, `tests/sysroot_acquire_test.py`, `tests/install_preflight_test.py`.
