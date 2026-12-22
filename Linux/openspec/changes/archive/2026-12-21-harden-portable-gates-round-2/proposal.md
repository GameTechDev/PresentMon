# Proposal

## Why

A second review pass found more ways for host contamination to pass the portable gates (linker arguments
forwarded through the compiler driver, `-iwithsysroot` paths that leave the sysroot, symlink chains the sysroot
self-containment check accepted), and gaps in the release deploy, the installer preflight, the old-glibc runtime test
driver, and sysroot download handling. Each lets a build, a package, or a CI run succeed or hang when it should fail
clearly.

## What Changes

- The host-leakage check unwraps `-Wl,` and `-Xlinker` forwarded arguments, and rejects `-iwithsysroot` paths that
  resolve outside the sysroot.
- The sysroot self-containment check follows directory symlinks when deciding whether a link leaves the sysroot.
- Sysroot downloads that end before the announced length, or with an incomplete read, are retried.
- Release packaging always enables the tests, the layer probe, and presentbench2 when configuring; the caller can
  select a versioned compiler (`PMON_DEPLOY_CXX`); a failing sysroot setup removes staging like the other portable
  checks.
- The installer treats a dangling `BUILD_INFO.json` symlink as damaged metadata instead of absent.
- The old-glibc runtime test driver kills a timed-out step's whole process group, bounds the output drain, and prints
  captured stdout as well as stderr for failed steps.

## Capabilities

### New Capabilities

### Modified Capabilities
- `toolchain/portable-preset`: the host-leakage check covers forwarded linker arguments and escaping sysroot-relative
  includes.
- `toolchain/portable-sysroot`: self-containment follows directory links; truncated downloads are retried.
- `release/glibc-compat-gate`: release packaging forces the portable test targets on, accepts a compiler selection,
  and cleans staging on sysroot setup failure; the runtime test steps are bounded and report full output.
- `release/platform-baseline`: a dangling metadata link is damaged metadata.

## Impact

- `scripts/portable/check-host-leakage.py`, `scripts/portable/sysroot.py`,
  `scripts/portable/run-old-glibc-runtime-test.py`, `scripts/deploy-presentmon.sh`, `scripts/package/install.sh`,
  `docs/COMPILERS.md`.
- Tests: `tests/host_leakage_test.py`, `tests/sysroot_acquire_test.py`, `tests/runtime_confinement_test.py`,
  `tests/deploy_gate_failure_test.py`, `tests/install_preflight_test.py`.
- New deploy input: the `PMON_DEPLOY_CXX` environment variable.
