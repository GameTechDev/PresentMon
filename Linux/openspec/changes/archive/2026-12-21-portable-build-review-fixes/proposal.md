# Proposal

## Why

A code review of the portable build (after review rounds 1 to 4) found no blocking defect, but it
found one developer-facing correctness bug, two coverage gaps, and hardening that costs more than it protects:

- The portable toolchain re-reads the sysroot cache location from the calling shell on every configure. A tree first
  configured with a one-shot `PMON_SYSROOT_CACHE_DIR=... cmake --preset portable-release` (the example in
  `docs/COMPILERS.md`) breaks on the next automatic reconfigure from a shell without that variable: the default cache
  is used, possibly downloading the sysroot again, and configure fails with "delete this build tree". The deploy script
  has the same blind spot, because it resolves the sysroot for the runtime check independently of the build tree.
- `install.sh` carries about 140 lines of bash and awk JSON parsing, plus 25 tests, only to read one value that the
  deploy script itself writes.
- CI no longer builds any host-native preset, and the Vulkan layer's export list is applied only in portable builds.
  Host-only code paths and export-surface regressions therefore surface late, or only at release time.
- Small leftovers: libdecor is pinned, allowlisted, and installed in CI, but nothing uses it. Bumping the acquisition
  format does not reconfigure existing trees. The toolchain can pick up a Python 2 `python`. The CI script-test list
  is hardcoded. The GCC installation directory is chosen differently by the toolchain and the host-leakage check.

Viability: every item is a local edit to existing scripts, CMake, specs, or CI. None changes the portable build's
outputs or its fail-closed guarantees, and together the items remove more code than they add.

## What Changes

- The portable toolchain records the resolved sysroot cache directory in each build tree's CMake cache on first
  configure and uses it for every later configure, whatever the calling shell's environment holds. The deploy script
  reads that recorded directory and never acquires a sysroot of its own.
- **BREAKING (package format)**: release packages carry a one-line `MIN_GLIBC` file, and `install.sh` reads its
  baseline from that file instead of parsing `BUILD_INFO.json`. `BUILD_INFO.json` keeps `minGlibc` for information
  only. The JSON structure checks and their tests are removed.
- CI gains a second job that builds the host-native `clang-release` preset and runs the CI-tagged unit tests.
- The Vulkan layer's export list applies in every preset, not only the portable one.
- libdecor is removed from the sysroot manifest, the gate's executable allowlist, and the CI runtime packages.
- Portable build trees reconfigure when the sysroot acquisition tool changes, not only when the manifest changes.
- The portable toolchain accepts only `python3`.
- The CI unit-test runner discovers `tests/*_test.py` by pattern.
- The host-leakage check takes the sysroot GCC installation directory from the acquisition tool's constant.
- The sysroot self-containment check drops its pkg-config `Cflags`/`Libs` flag parsing (added in round 4). Flag paths
  that reach the build are already checked by the host-leakage check. Variable-assignment containment stays. This item
  is self-contained in the last task group and can be dropped without affecting the others.

## Capabilities

### New Capabilities

### Modified Capabilities
- `toolchain/portable-preset`: a build tree pins its sysroot cache location; trees reconfigure when the acquisition
  tool changes.
- `toolchain/portable-sysroot`: libdecor is no longer part of the sysroot; pkg-config flag-field containment moves to
  the host-leakage check.
- `release/platform-baseline`: the package records its baseline in `MIN_GLIBC`; the installer preflight reads that file.
- `release/glibc-compat-gate`: libdecor leaves the executable allowlist; the layer export list applies in every preset;
  release packaging uses the build tree's recorded sysroot.
- `ci/portable-build`: CI also builds and unit-tests the host-native release preset; script tests are discovered by
  pattern.

## Impact

- CMake: `cmake/PmonPortableToolchain.cmake`, top-level `CMakeLists.txt` (portable block),
  `PresentMon/shared/VulkanLayer/CMakeLists.txt`.
- Scripts: `scripts/deploy-presentmon.sh`, `scripts/package/install.sh`, `scripts/run-ci-unit-tests.sh`,
  `scripts/portable/check-glibc-compat.py`, `scripts/portable/check-host-leakage.py`, `scripts/portable/sysroot.py`,
  `scripts/portable/regenerate-sysroot-manifest.sh`, `scripts/portable/sysroot.manifest` (regenerated; new sysroot key,
  so every cache, including CI's, misses once).
- CI: `.github/workflows/linux-build.yml` (new host job; libdecor removed from the portable job).
- Tests: `tests/install_preflight_test.py` (rewritten around `MIN_GLIBC`), `tests/deploy_gate_failure_test.py`,
  `tests/glibc_gate_test.py`, `tests/sysroot_acquire_test.py`.
- Docs: `docs/COMPILERS.md`, `README.md` (CI paragraph).
- Users: packages built after this change refuse installation on old glibc exactly as before; a package directory
  without `MIN_GLIBC` (a development copy) skips the check with a warning, as a package without `BUILD_INFO.json`
  did before.
