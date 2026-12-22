# Proposal

## Why

A fifth review pass found another way for the glibc gate to fail open. An ELF that uses extended section numbering
stores its section count in section header 0 and sets `e_shnum` to zero; the gate read `e_shnum` alone, saw no
sections, and passed a dynamic ELF as dependency-free.

## What Changes

- The glibc gate reads the real section count from section header 0 when `e_shnum` is zero, and rejects an extended
  count that is zero or larger than the file.

## Capabilities

### New Capabilities

### Modified Capabilities
- `release/glibc-compat-gate`: extended section numbering is read, or rejected when invalid.

## Impact

- `scripts/portable/check-glibc-compat.py`.
- Tests: `tests/glibc_gate_test.py`.
