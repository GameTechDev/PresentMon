# Proposal

## Why

The pkg-config containment check added in round 3 covers only variable assignments. A `.pc` file whose `Cflags`,
`Libs` or `Libs.private` fields point at host include or library directories still passes, so acquisition can publish a
sysroot that hands host paths to the build.

## What Changes

- The sysroot self-containment check also expands and validates the path operands of the pkg-config `Cflags`,
  `Cflags.private`, `Libs` and `Libs.private` fields.

## Capabilities

### New Capabilities

### Modified Capabilities
- `toolchain/portable-sysroot`: pkg-config flag fields are checked for paths outside the sysroot.

## Impact

- `scripts/portable/sysroot.py`.
- Tests: `tests/sysroot_acquire_test.py`.
