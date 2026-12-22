# Proposal

## Why

Release binaries built on the Ubuntu 26.04 dev box (glibc 2.43, GCC 15 libstdc++) do not load on older distros: on an MSI
Claw running SteamOS (glibc 2.41) the Vulkan loader silently drops the PresentMon layer with "libm.so.6: version
GLIBC_2.43 not found", and capture ends with "no graphics runtime connected". Inspection of the release build shows
two independent walls: glibc symbol versions (the layer needs 2.43, presentmon and presentbench2 need 2.38, all from
header redirects such as C23 `__isoc23_strtol` and new libm versions, not from deliberate use of new APIs), and a
dynamic dependency on GCC 15 libstdc++ (GLIBCXX_3.4.34), which no distro older than about 2025 provides.

Viability: building with the existing host clang 21 + lld against a pinned glibc 2.35 sysroot that also supplies GCC
15.2 libstdc++ (available for Ubuntu 22.04 from the Ubuntu toolchain PPA) removes both walls without source changes or
a second toolchain. The biggest risk is getting the sysroot to integrate cleanly with clang, lld, CMake package
discovery, and the FetchContent dependencies, and keeping host headers and libraries from leaking back in.

## What Changes

- Add an opt-in portable release build: a CMake preset that compiles with the host clang 21 and lld against a glibc
  2.35 (Ubuntu 22.04) sysroot, statically links the C++ runtime into every shipped binary, and builds the full tree
  including tests. A portable build tree records its sysroot cache directory on first configure and reconfigures when
  the manifest or the acquisition tool changes. Existing host presets (debug, release, ASan, TSan) and the plain
  clone, configure, build flow are unchanged, except that the Vulkan layer's export list now applies in every preset.
- Add a reproducible sysroot: a checked-in manifest of pinned Ubuntu 22.04 and toolchain-PPA packages (only what the
  build, link, and runtime test need; no interpreters, packaging tools, or unused libraries such as libdecor), fetched
  from snapshot archives, checksum-verified, and unpacked rootless on first portable configure into a per-user cache
  (shared by clones and worktrees, overridable) keyed by the manifest and the acquisition format version. No container
  runtime, root, or distro-specific package manager is needed to consume it. The maintainer regeneration tool
  authenticates the snapshot indexes against pinned signing keys.
- Add a glibc compatibility gate: every shipped ELF must require no glibc symbol version above 2.35 (all version
  components compared; non-numeric `GLIBC_` names rejected), no libstdc++ or libgcc_s, and only allowlisted shared
  libraries (a narrower list for the layer); the layer may export only its Vulkan entry points. The gate runs as a
  test in the portable build and blocks release packaging. A host-leakage check runs beside it in the portable test
  suite.
- Add an old-glibc runtime test: portable test executables, `presentmon --version`, and a layer load are executed
  under the sysroot's own glibc 2.35 dynamic loader, proving runtime loading on the baseline (not only link-time
  compatibility) without a VM or container; the test also verifies that every loaded library came from the sysroot,
  because the loader would otherwise silently fall back to host libraries.
- Release packaging (the existing deploy script) builds with the portable preset from a verified portable
  configuration, runs the gate and the runtime test against the build tree's recorded sysroot, records the glibc
  baseline in a one-line `MIN_GLIBC` file (and informationally in `BUILD_INFO.json`), and offers no way to substitute
  a binary. The package installer refuses, with a clear message, to install on a host whose glibc is older than
  `MIN_GLIBC`, or when `MIN_GLIBC` exists but is unreadable or malformed.
- The GitHub Actions Linux workflow builds the portable preset with clang 21 (installed from the LLVM apt repository
  through a committed, fingerprint-pinned key; no downloaded installer script), runs the gate, the old-glibc runtime
  test, and the host-leakage check, and caches the sysroot by its key. A second job builds and unit-tests the
  host-native `clang-release` preset.
- Release builds move from the `clang-release` build tree to the portable preset's build tree; anything that assumed
  release artifacts live under `build/clang-release` must follow.

## Capabilities

### New Capabilities
- `toolchain/portable-sysroot`: how the baseline sysroot is defined (pinned manifest), regenerated (authenticated
  indexes, minimal closure), acquired (rootless fetch and verification), cached, checked for self-containment, and how
  acquisition failures are reported.
- `toolchain/portable-preset`: the opt-in portable preset: host compiler and linker against the sysroot, static C++
  runtime, host-leakage check, build-tree pinning of the sysroot cache, which presets stay host-native, and the
  guarantee that the default developer flow is unaffected.
- `release/glibc-compat-gate`: the ELF compatibility rules every shipped binary must satisfy, the old-glibc runtime
  test, and where they are enforced (portable build tests and release packaging).
- `release/platform-baseline`: how a release package declares its minimum glibc and how the installer enforces it.
- `ci/portable-build`: what CI builds, which toolchain it uses, and which checks it runs on every push and pull
  request.

### Modified Capabilities
- None (no specs existed before this change).

## Impact

- Build system: `CMakePresets.json` gains portable presets; new CMake toolchain and sysroot bootstrap logic under
  `cmake/`; the Vulkan layer gains a linker version script in every preset and static C++ runtime linkage in the
  portable build.
- Scripts: new `scripts/portable/` tooling (manifest, parser, acquisition, regeneration, gate, runtime test,
  host-leakage check, pinned index signing keys) and `scripts/ci/install-llvm.sh` with its pinned key;
  `scripts/deploy-presentmon.sh` switches to the portable preset and invokes the gate; `scripts/package/install.sh`
  gains a `MIN_GLIBC` preflight; `scripts/run-ci-unit-tests.sh` discovers script tests by pattern.
- CI: `.github/workflows/linux-build.yml` (repository root) gains the portable job with the sysroot cache and a
  host-native job.
- Package format: release packages carry `MIN_GLIBC`; `BUILD_INFO.json` gains `minGlibc` (informational) and the
  sysroot manifest digest.
- Network: the first portable configure downloads the pinned packages from `snapshot.ubuntu.com` and
  `snapshot.ppa.launchpadcontent.net` (including one newer kernel-header package from which only `drm/xe_drm.h` is
  taken); later configures are offline. The measured package count and size are documented in `docs/COMPILERS.md`.
- Binary size: each shipped binary grows by roughly 1 to 2 MB from the static C++ runtime.
- Supported targets: any x86-64 distro with glibc 2.35 or newer (Ubuntu 22.04+, Debian 12+, Arch, CachyOS, Bazzite,
  SteamOS). Source code may not call glibc functions newer than 2.35 directly (none do today).
- Out of scope: a published prebuilt sysroot tarball, container-based sysroot production, running presentmon inside a
  container, and statically linking or bundling glibc.
