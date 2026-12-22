# Proposal

## Why

Review of the portable glibc builds showed that the release gates and the sysroot tooling accept inputs they
should reject. A gate that passes a binary which cannot load on glibc 2.35, or a build that pulls in host headers or
libraries, defeats the pinned-baseline guarantee the portable preset exists to provide. The sysroot manifest is also
trusted by every portable build, so the indexes it is generated from must be authenticated.

## What Changes

- The glibc compatibility gate rejects `GLIBC_` version names that are not numeric releases (for example
  `GLIBC_ABI_DT_RELR`, introduced by `-z pack-relative-relocs`).
- The host-leakage check resolves symlinks before testing containment, checks `--gcc-install-dir` (joined and
  separate), and checks bare absolute library and object operands on compile and link lines.
- Manifest regeneration verifies every snapshot index against pinned signing keys (Ubuntu archive and the
  ubuntu-toolchain-r/test PPA) and writes no manifest when verification fails.
- Manifest regeneration applies the declared package exclusions inside the minimal-closure computation instead of
  filtering the resolved set first.
- Sysroot acquisition stops retrying permanent HTTP client errors; transient failures keep their bounded backoff.

## Capabilities

### New Capabilities

### Modified Capabilities
- `release/glibc-compat-gate`: the glibc version ceiling also rejects non-numeric `GLIBC_` version names.
- `toolchain/portable-preset`: the host-leakage check covers symlinked paths, GCC installation directories, and bare
  library and object operands.
- `toolchain/portable-sysroot`: manifest regeneration authenticates the snapshot indexes; permanent download errors
  fail promptly.

## Impact

- `scripts/portable/check-glibc-compat.py`, `scripts/portable/check-host-leakage.py`,
  `scripts/portable/regenerate-sysroot-manifest.sh`, `scripts/portable/sysroot.py`.
- New pinned public keys in `scripts/portable/keys/`.
- Tests: `tests/glibc_gate_test.py`, `tests/host_leakage_test.py`, `tests/sysroot_acquire_test.py`; a Python 3.9
  import fix in `tests/deploy_gate_failure_test.py`.
- The committed `sysroot.manifest` does not change (regeneration is byte-identical).
