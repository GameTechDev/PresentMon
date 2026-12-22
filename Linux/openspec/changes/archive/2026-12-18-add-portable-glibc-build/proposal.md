# Proposal

## Why

Release binaries built on the Ubuntu 26.04 dev box (glibc 2.43, GCC 15 libstdc++) do not load on older distros: on an MSI
Claw running SteamOS (glibc 2.41) the Vulkan loader silently drops the PresentMon layer with "libm.so.6: version
GLIBC_2.43 not found", and capture ends with "no graphics runtime connected". Inspection of the current release build
shows two independent walls: glibc symbol versions (the layer needs 2.43, presentmon and presentbench2 need 2.38, all
from header redirects such as C23 `__isoc23_strtol` and new libm versions, not from deliberate use of new APIs), and a
dynamic dependency on GCC 15 libstdc++ (GLIBCXX_3.4.34), which no distro older than about 2025 provides.

Viability: building with the existing host clang 21 + lld against a pinned glibc 2.35 sysroot that also supplies GCC
15.2 libstdc++ (available for Ubuntu 22.04 from the Ubuntu toolchain PPA) removes both walls without source changes or
a second toolchain. The biggest risk is getting the sysroot to integrate cleanly with clang, lld, CMake package
discovery, and the FetchContent dependencies.

## What Changes

- Add an opt-in portable release build: a CMake preset that compiles with the host clang 21 and lld against a glibc
  2.35 (Ubuntu 22.04) sysroot, statically links the C++ runtime into every shipped binary, and builds the full tree
  including tests. Existing host presets (debug, release, ASan, TSan) and the plain clone, configure, build flow are
  unchanged.
- Add a reproducible sysroot: a checked-in manifest of pinned Ubuntu 22.04 and toolchain-PPA packages (only what the
  build, link, and runtime test need; no interpreters or packaging tools), fetched from snapshot archives,
  checksum-verified, and unpacked rootless on first portable configure into a per-user cache (shared by clones and
  worktrees, overridable) keyed by the manifest and the acquisition format version. No container runtime, root, or
  distro-specific package manager is needed to consume it.
- Add a glibc compatibility gate: every shipped ELF must require no glibc symbol version above 2.35, no libstdc++ or
  libgcc_s, and only allowlisted shared libraries (a narrower list for the layer); the layer may export only its Vulkan
  entry points. The gate runs as a test in the portable build and blocks release packaging. A host-leakage check runs
  beside it in the portable test suite.
- Add an old-glibc runtime test: portable test executables, `presentmon --version`, and a layer load are executed
  under the sysroot's own glibc 2.35 dynamic loader, proving runtime loading on the baseline (not only link-time
  compatibility) without a VM or container; the test also verifies that every loaded library came from the sysroot,
  because the loader would otherwise silently fall back to host libraries.
- Release packaging (the existing deploy script) builds with the portable preset, runs the gate, and records the glibc
  baseline in `BUILD_INFO.json`; the package installer refuses, with a clear message, to install on a host whose glibc
  is older than the recorded baseline, or when the recorded baseline is missing or unreadable.
- The GitHub Actions Linux job switches from the host `clang-release` preset with clang 19 to the portable preset with
  clang 21, and additionally runs the gate and the old-glibc runtime test.
- Release builds move from the `clang-release` build tree to the portable preset's build tree; anything that assumed
  release artifacts live under `build/clang-release` must follow.

## Capabilities

### New Capabilities
- `toolchain/portable-sysroot`: how the baseline sysroot is defined (pinned manifest), acquired (rootless fetch and
  verification), cached, and how acquisition failures are reported.
- `toolchain/portable-preset`: the opt-in portable preset: host compiler and linker against the sysroot, static C++
  runtime, which presets stay host-native, and the guarantee that the default developer flow is unaffected.
- `release/glibc-compat-gate`: the ELF compatibility rules every shipped binary must satisfy and the old-glibc runtime
  test, and where they are enforced (portable build tests and release packaging).
- `release/platform-baseline`: how a release package declares its minimum glibc and how the installer enforces it.
- `ci/portable-build`: what CI builds, which toolchain it uses, and which checks it runs on every push and pull
  request.

### Modified Capabilities
- None (no specs exist yet).

## Impact

- Build system: `CMakePresets.json` gains portable presets; new CMake toolchain and sysroot bootstrap logic under
  `cmake/`; the Vulkan layer and executables gain static C++ runtime linkage in the portable build only.
- Scripts: `scripts/deploy-presentmon.sh` switches to the portable preset and invokes the gate;
  `scripts/package/install.sh` gains a glibc preflight; a maintainer-only manifest regeneration helper is added.
- CI: `.github/workflows/linux-build.yml` (repository root) changes preset and compiler and caches the sysroot.
- Network: the first portable configure downloads the pinned packages from `snapshot.ubuntu.com` and
  `snapshot.ppa.launchpadcontent.net` (including one newer kernel-header package from which only `drm/xe_drm.h` is
  taken); later configures are offline. The first manifest pinned 77 packages (about 55 MB, 181 MB unpacked) because
  its closure included the essential package set; the minimal manifest is smaller, and its measured size is documented
  in the developer docs.
- Binary size: each shipped binary grows by roughly 1 to 2 MB from the static C++ runtime.
- Supported targets: any x86-64 distro with glibc 2.35 or newer (Ubuntu 22.04+, Debian 12+, Arch, CachyOS, Bazzite,
  SteamOS). Source code may not call glibc functions newer than 2.35 directly (none do today).
- Out of scope: a published prebuilt sysroot tarball, container-based sysroot production, running presentmon inside a
  container, and statically linking or bundling glibc.
