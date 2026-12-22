# Proposal

## Why

An eighth review pass found two real gaps. The glibc gate compared only the major and minor parts of a GLIBC_ version,
so a requirement such as `GLIBC_2.35.1` passed a 2.35 baseline even though it is above it. The CI workflow downloaded
and ran the moving `apt.llvm.org/llvm.sh` script as root, the one input to the CI toolchain that was neither pinned nor
verified.

## What Changes

- The glibc gate compares full three-component versions (a missing patch counts as 0), so a patch version above the
  baseline is rejected.
- CI installs clang and lld from the LLVM apt repository using a signing key committed in the repository and checked
  against a pinned fingerprint, through one script used by both CI jobs. No remote script is downloaded or run.
- The old-glibc runtime test's module documentation no longer claims a blind spot that does not exist: the loader logs
  `calling init:` for every loaded object, including one with no initializer (checked against the glibc 2.35 loader).

## Capabilities

### New Capabilities

### Modified Capabilities
- `release/glibc-compat-gate`: the version ceiling covers the patch component.
- `ci/portable-build`: the CI toolchain comes from a key-pinned repository, not a downloaded script.

## Impact

- `scripts/portable/check-glibc-compat.py`, `scripts/portable/run-old-glibc-runtime-test.py` (documentation only),
  `scripts/ci/install-llvm.sh` (new), `scripts/ci/keys/apt-llvm-org.asc` (new),
  `.github/workflows/linux-build.yml`.
- Tests: `tests/glibc_gate_test.py`, `tests/install_llvm_test.py` (new).
