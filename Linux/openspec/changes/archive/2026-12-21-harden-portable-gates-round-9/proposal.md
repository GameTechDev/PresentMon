# Proposal

## Why

A review pass kept questioning whether the old-glibc runtime test's confinement check sees a loaded library that has no
initializer. It does (the loader logs a record for every object), but no test proved it, so the claim in the module
documentation stayed open to challenge.

## What Changes

- A test loads a shared library with no initializer, no init array and no constructor under a real loader and shows
  that the confinement check's trace parser reports it.
- The confinement requirement states that such a library is covered.

## Capabilities

### New Capabilities

### Modified Capabilities
- `release/glibc-compat-gate`: the confinement requirement covers libraries without initializers.

## Impact

- Tests: `tests/runtime_confinement_test.py`. No product or script code changes.
