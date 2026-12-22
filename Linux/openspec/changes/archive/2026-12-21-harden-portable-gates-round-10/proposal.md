# Proposal

## Why

The glibc gate de-duplicates files by real path and keeps the first name in sorted order, but it decided "this is the
Vulkan layer" from the kept name alone. A symlink such as `a-layer-alias.so` pointing at `libpmon_vulkan_layer.so`
sorts first, is kept, and turns the layer into an ordinary executable: it gets the wider needed-library allowlist and
skips the export-surface check.

## What Changes

- The gate identifies the layer by its own name or by the name of the file a symlink resolves to, so the layer's
  stricter dependency and export checks apply whichever name survives de-duplication.

## Capabilities

### New Capabilities

### Modified Capabilities
- `release/glibc-compat-gate`: a symlink alias of the layer is checked as the layer.

## Impact

- `scripts/portable/check-glibc-compat.py`.
- Tests: `tests/glibc_gate_test.py`.
