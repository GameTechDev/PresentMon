# Proposal

## Why

A sixth review pass found that the sysroot verification command reports `self-contained` for a root it never
inspected: `os.walk` yields nothing for a missing path or a regular file, so a mistyped or deleted sysroot passes.

## What Changes

- The sysroot self-containment check reports a root that does not exist or is not a directory as a violation, so the
  `check` command exits non-zero instead of printing `self-contained`.

## Capabilities

### New Capabilities

### Modified Capabilities
- `toolchain/portable-sysroot`: a root that cannot be inspected is not self-contained.

## Impact

- `scripts/portable/sysroot.py`.
- Tests: `tests/sysroot_acquire_test.py`.
