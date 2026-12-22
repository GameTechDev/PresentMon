# Design

## Context

See proposal.md (Why) for the failure and its two causes. Facts measured on the dev box that shape the approach:

- The release build was host-native: presets only selected `clang++`; the system linker, headers, glibc 2.43, and
  GCC 15.2 libstdc++ came from Ubuntu 26.04. No preset used a toolchain file, sysroot, or `-march` flag.
- Every glibc symbol above 2.35 in the outputs comes from header redirects (C23 `__isoc23_strtol` family and `fmodf` at
  2.38; new default versions of `acosf`, `atan2f`, `sqrtf` at 2.43). The only newer kernel interfaces the code calls
  directly (`memfd_create`, `getrandom`) predate 2.35.
- Every output depended dynamically on GCC 15 libstdc++ (GLIBCXX_3.4.34). The code needs at least libstdc++ 14
  (`std::ranges::to`, heavy `std::format` use) and is developed against 15.2.
- The Vulkan layer already compiles with hidden visibility, links its internal static libraries with
  `--exclude-libs,ALL`, exports only five Vulkan entry points, and imports no Vulkan loader symbols. presentbench2 and
  the unit tests import only Vulkan 1.0/1.1 loader exports. Nothing in the product uses libdecor.
- Ubuntu 22.04 ships glibc 2.35. The Ubuntu toolchain PPA publishes GCC 13, 14, 15.2, and 16 for 22.04. Both the
  Ubuntu archive and the PPA are served by timestamped snapshot services.
- The dev box has clang 21, lld, cmake, ninja, `dpkg-deb`, `ar`, `zstd`, but no docker or podman. CI ran on GitHub's
  ubuntu-24.04 image (libstdc++ 14) with clang 19 and the host-native `clang-release` preset.
- `scripts/deploy-presentmon.sh` hardcoded `clang-release`; `run-ci-unit-tests.sh` and `run-integration-tests.sh`
  already accept `--preset`.

## Goals / Non-Goals

**Goals:**
- One configuration (the portable preset) whose outputs run on any x86-64 glibc distro at or above 2.35, built on the
  current dev box with its clang 21.
- Prove runtime loading on the baseline on every portable test run, not only link-time compatibility.
- Zero change to the first-time developer experience for host-native presets.
- Fail closed everywhere: no silent fallback to host libraries, no release with an unverified binary, no gate that
  passes an input it cannot fully read.

**Non-Goals:**
- Supporting older kernels: the runtime test runs on the build host's kernel, so kernel feature availability on
  targets is not verified by this change.
- A portable Debug preset, portable sanitizer builds, or non-x86-64 architectures.
- Garbage collection of stale cached sysroots.
- Moving an existing build tree to another sysroot cache without deleting the tree.
- Spaces in the sysroot cache path or compiler directory (configure fails with a diagnostic instead).
- Updating out-of-repo developer tooling that references `build/clang-release`; see Migration Plan.

## Component Organization

All build-time tooling lives under the Linux product tree; nothing here is linked into product code except the layer
export list.

| Component | Kind | Placement | Responsibility |
|---|---|---|---|
| Sysroot manifest | data | `scripts/portable/` | Pins packages, overlays, snapshot timestamps, and the single glibc baseline (D1, D2) |
| Manifest parser | script library | `scripts/portable/` | Parses and validates the manifest; the only reader of its format |
| Acquisition tool | script | `scripts/portable/sysroot.py` | Download, verify, unpack, normalize, self-containment check, cache publish, sysroot key and format version, GCC installation directory constant (D2, D3) |
| Regeneration tool and index keys | maintainer script, data | `scripts/portable/`, `scripts/portable/keys/` | Authenticates snapshot indexes, resolves the minimal closure, rewrites the manifest (D2) |
| Portable toolchain | CMake toolchain file | `cmake/` | Ensures the sysroot before compiler checks; compiler, lld, python3, find-root and pkg-config confinement, static runtime, cache-directory pinning (D3, D4, D5) |
| Portable preset | CMake presets | `CMakePresets.json` | Selects the toolchain; configure, build, and test presets |
| Layer export list | linker version script | beside the Vulkan layer sources | Pins the layer's exports in every preset (D5) |
| Compatibility gate | script | `scripts/portable/` | ELF rules: glibc ceiling, no C++ runtime, two-tier allowlist, layer export surface (D6) |
| Runtime test driver and layer probe | script and test executable | `scripts/portable/`; probe under the portable tests directory | Runs outputs under the sysroot loader and checks confinement (D7) |
| Host-leakage check | script | `scripts/portable/` | Compile, link, and search-path confinement, registered as a portable test (D4) |
| Portable test registration | CMake test directory | portable tests directory, included only when the portable option is on | Registers gate, runtime test, and leakage check with one label |
| Deploy script | script | `scripts/` | Builds the portable preset from a verified configuration, runs gate and runtime test on staged files, writes the baseline (D8) |
| Package installer | shipped script | package scripts | `MIN_GLIBC` preflight before any change (D8) |
| CI LLVM installer and key | script, data | `scripts/ci/`, `scripts/ci/keys/` | Installs clang and lld from a key-pinned apt repository (D9) |
| CI workflow | workflow | repository root `.github/workflows/` | Portable job with checks and sysroot cache; host-native job (D9) |
| Script tests | test harness | `tests/*_test.py` | Hermetic tests for parser, acquisition, gate, leakage, confinement parsing, deploy, installer, CI installer |

**Layering and dependency direction.** The manifest parser depends on nothing. The acquisition tool, regeneration
tool, and gate depend on the parser; nothing else reads the manifest directly. The host-leakage check imports the
GCC installation directory constant from the acquisition tool. The toolchain, the deploy script, and CI obtain the
sysroot path, sysroot key, baseline, and manifest digest only through the acquisition tool's command interface. The
gate, runtime test, and leakage check never acquire or modify a sysroot; they only read one. Product sources depend on
none of these components; the portable option is the only switch, and host presets never include the toolchain or the
portable test directory.

**Ownership.** The acquisition tool owns the cache directory, its lock, staging directories, published entries, and
validity markers; published entries are read-only to everyone else. The manifest owns the baseline value. A portable
build tree owns its recorded sysroot cache directory. The deploy script owns the staging directory, `dist/`, and the
deploy history.

**Interfaces.** Acquisition tool: prints exactly one value on stdout (sysroot root path, key, digest, or a header
value), diagnostics on stderr, non-zero exit naming the failing item. Gate, runtime test, and leakage check: take paths
as arguments, print one line per violation, exit non-zero after reporting all violations. Installer preflight: reads
`MIN_GLIBC` from the package root.

## Forces and Tensions

- **Breadth versus friction.** A lower baseline reaches more distros but needs an old sysroot; every extra
  prerequisite (container runtime, sudo, distro package manager) costs adoption. Resolved by making the sysroot a pure
  download-and-unpack of pinned files.
- **Test what you ship versus keep the default flow untouched.** Resolved by keeping host presets as the daily flow
  while CI and releases use the portable preset and run the full portable test suite; CI also builds the host-native
  release preset so host-only code paths keep compiling.
- **Isolation inside foreign processes versus size and simplicity.** The layer runs inside games that carry their own
  C++ runtime; a private static runtime avoids version clashes but grows every binary and puts a second C++ runtime in
  the process. Accepted, because dynamic libstdc++ cannot work on targets older than GCC 15.
- **Reproducibility versus freshness.** Pinned snapshots never drift, but upgrades become deliberate manifest bumps.
- **Link-time proof versus runtime proof.** Host tests run on glibc 2.43 and cannot see runtime failures on older
  glibc. Resolved by running binaries under the sysroot's own glibc 2.35 loader.

## Alternatives Considered

Ranked against the chosen approach (host clang 21 + lld against a pinned Ubuntu 22.04 sysroot assembled from snapshot
packages without containers):

1. **Same sysroot, produced by a container running Ubuntu 22.04 and apt.** Closest runner-up; the output is
   identical. Lost because no container runtime is installed on the dev box (installing one needs sudo), every
   developer and CI job would need one, it still needs snapshot pinning to be reproducible, and its only advantage
   (apt resolving dependencies) is covered by the maintainer regeneration tool.
2. **Build releases in an Ubuntu 22.04 environment** with clang from apt.llvm.org. Lost because it abandons the dev box
   as the release builder and the locally tested binaries would differ from shipped ones.
3. **Zig's `cc` with glibc version targeting.** Lost because it replaces both the compiler and the C++ standard library
   (libc++), changing `std::format` and other library behavior across a large codebase.
4. **Symbol-version pinning on the host toolchain** (`.symver` headers, disabling C23 redirects) plus static host
   libstdc++. Rejected: the host `libstdc++.a` itself references post-2.35 glibc symbols.

## Decisions

### D1. Baseline: glibc 2.35, Ubuntu 22.04 sysroot, GCC 15.2 libstdc++
C++ language features come from clang 21; library features come from the libstdc++ the sysroot can supply. Ubuntu
22.04 is the oldest base with a pinned GCC 15.2 libstdc++ available, so it matches today's features while reaching
Ubuntu 22.04+, Debian 12+, Arch, CachyOS, Bazzite, and SteamOS.
- Debian 12 (2.36): only GCC 12 libstdc++; today's code would not compile.
- Ubuntu 24.04 (2.39): same features, fewer distros.
- glibc 2.41: Debian 13 tops out at GCC 14; Ubuntu 25.04 is end of life.

The baseline value is defined once, alongside the manifest, and consumed by the toolchain, the gate, the package
metadata, and (through `MIN_GLIBC`) the installer; no component hardcodes its own copy.

### D2. Sysroot definition and acquisition: pinned manifest, rootless download and unpack
The sysroot is the union of a pinned set of Ubuntu 22.04 and toolchain-PPA `.deb` packages, listed in a
version-controlled, line-oriented manifest (per package: name, version, SHA-256, snapshot URL; plus a header recording
the snapshot timestamps and the glibc baseline). Acquisition downloads each package, verifies its digest, unpacks it
with `dpkg-deb` or `ar` plus `tar`, then normalizes the tree: absolute symlinks are rewritten to stay inside the
sysroot, every GNU ld linker script is rewritten regardless of its file name (glibc ships scripts named `.so` and `.a`,
for example `libm.a`), and symlinks left dangling by deliberately excluded packages are removed. A `.deb` is only an
archive, so build hosts of any distro work.

**Self-containment check.** Run by acquisition before publishing and by the `check` command. It reports a symlink or
linker script that leaves the sysroot (symlinks judged by `realpath` on both sides, so a `..` through a directory link
cannot escape unnoticed), a dangling symlink, a pkg-config variable assignment that is absolute or whose expansion of
`${variable}` and `${pcfiledir}` references leaves the sysroot, and a root that does not exist or is not a directory
(a check that inspected nothing must not report success). pkg-config `Cflags` and `Libs` path operands are not judged
here; the host-leakage check judges the flags that actually reach the build (D4).

**Downloads.** Timeouts, HTTP 408 and 429, server errors, responses shorter than the announced `Content-Length`, and
incomplete reads or other protocol errors are retried with bounded backoff and end with an error naming the package.
Other client errors (for example 403 and 404) fail on the first request.

**Minimal closure.** Only development files needed to compile and link are pinned, plus the runtime glibc, Vulkan
loader, wayland, and xcb libraries the old-glibc runtime test executes against, plus the library packages those need
at link time or for pkg-config resolution (for example a `Requires.private` dependency such as libffi). Interpreters,
package-management and archiving tools, build-time programs the host supplies, unused libraries (libdecor), and their
dependencies are excluded. A closure resolved against an empty package database otherwise drags in the whole essential
set (the first committed manifest pinned 77 packages for a 181 MB sysroot). The regeneration tool owns this rule: it
applies the exclusions inside the closure computation (so a dependency whose first alternative is excluded is cut
rather than falling through to another alternative), and fails when the resulting closure contains an interpreter,
package-management tool, or archiver.

**Authenticated regeneration.** The maintainer-only regeneration tool resolves the closure with unprivileged apt and
a private configuration pointed at the snapshots. The Ubuntu archive key and the ubuntu-toolchain-r/test PPA key are
vendored as armored public keys under `scripts/portable/keys/`, referenced with `signed-by=`, and their fingerprints
are recorded in the script; it also scans the `apt-get update` log for signature errors, so an unverified index fails
regeneration whatever apt's exit status. The manifest is the root of trust for every portable build, so it is never
written from unauthenticated indexes. Consumers never run this tool.

**Overlay packages.** The 22.04 kernel UAPI headers (5.15) predate `drm/xe_drm.h` (kernel 6.8). A manifest overlay is
a package pinned like any other but never unpacked wholesale: a header line names the package, one file inside it, and
a destination under `usr/include`. Acquisition extracts only those files, after all regular packages, and fails if the
destination already exists (overlays are strictly additive). The initial overlay takes only `drm/xe_drm.h` from the
jammy-updates `linux-hwe-6.8-headers` package. It lives only in the user cache and is not shipped.
- Alternatives: vendoring `xe_drm.h` (drift from the snapshot model, non-ASCII copyright line, extra include path);
  replacing `linux-libc-dev` with the HWE header package (raw kernel source tree, large blast radius); using the host's
  `/usr/include` (host leakage).

### D3. Sysroot cache: per-user, keyed, immutable, atomically published, pinned per build tree
- **Ownership and lifetime:** the cache directory (default under the user's XDG cache, overridable with
  `PMON_SYSROOT_CACHE_DIR`) owns published sysroots. A published sysroot is immutable. Each lives in a directory named
  by the **sysroot key**: a digest over the manifest bytes and an acquisition format version, a constant owned by the
  acquisition tool and bumped whenever unpacking, normalization, or verification would produce a different tree from
  the same manifest. Every consumer that names the sysroot (toolchain, deploy, CI cache key) obtains the key from the
  acquisition tool.
- **Synchronization:** acquisition takes an exclusive file lock, unpacks into a private staging directory, verifies
  self-containment, writes a validity marker holding the key, and renames the staging directory into place. Readers
  accept only a directory with a valid marker. Waiters re-check after acquiring the lock, so concurrent configures
  download once. Interrupted acquisitions leave only staging debris, which the next acquisition discards.
- **Build-tree pinning:** the CMake cache variable `PMON_SYSROOT_CACHE_DIR` (type `PATH`) holds the cache directory a
  portable tree uses. When it is set, the toolchain passes it as `--cache-dir` and warns if the environment names a
  different directory; otherwise the tool resolves the environment or default. The toolchain then records the
  resolved directory with `FORCE` (so an untyped command-line value becomes a `PATH` entry) and exports it to the
  environment for in-process `try_compile` scratch projects, which cannot see the parent cache. A tree first
  configured with a one-shot environment override therefore survives later automatic reconfigures from a shell
  without it. A changed sysroot path still requires a fresh tree (D4).
- Alternative: repo-local cache under `Linux/.cache/`. Lost because each worktree would download its own copy.

### D4. Toolchain integration and host-leakage check
The portable preset selects a CMake toolchain file. The toolchain file ensures the sysroot exists before any compiler
check runs, then configures the host clang (major version 21 or newer) with the sysroot and with the GCC 15.2
installation inside it, lld as the linker, and `python3` (only) for code generation. It fails with a diagnostic when
the sysroot, compiler directory, or lld path contains whitespace, because those paths are spliced into flag strings.
CMake's find-root rules resolve programs from the host and libraries, headers, and packages only from the sysroot;
pkg-config is confined to the sysroot's package directories. The top-level portable block adds the manifest and the
acquisition tool to `CMAKE_CONFIGURE_DEPENDS`, so a new sysroot key always triggers a reconfigure.

- **Leakage is checked continuously.** A host-leakage check is registered as a portable-only test (same label as the
  gate and runtime test). It fails when compile or link commands, the compiler's include search list, or the startup
  files and runtime libraries the link uses refer to anything outside the sysroot, the source tree, the build tree, and
  the compiler's resource directory. Paths are judged after symlinks are resolved. It covers include and library
  search directories, `--gcc-install-dir` (joined and separate), absolute operands ending in `.a`, `.so[.N]`, `.o`, or
  `.obj` (a static host archive leaves no `DT_NEEDED` entry for the gate), and arguments forwarded through `-Wl,` and
  `-Xlinker`, which are unwrapped into plain tokens first. It also fails when a compile command names the sysroot's
  own `usr/include` explicitly (which breaks libstdc++'s `#include_next` and signals a stale compiler probe)
  and when an `-iwithsysroot` path resolves outside the sysroot. It takes the GCC installation directory from the
  acquisition tool's constant.
- A manifest change makes an existing portable build tree fail its next configure with an instruction to delete the
  tree (its cached compiler probe names the old sysroot). This is intended fail-closed behavior, documented in the
  developer docs.
- **The compiler is part of the tree's identity.** A tree configured with a compiler override stays valid only while
  every later configure passes the same compiler; a configure that supplies a different one makes CMake discard the
  whole cache and reconfigure with only the compiler, losing the toolchain file and portable option while still
  exiting 0. The deploy therefore passes one compiler on every configure and verifies the configuration it
  gets (D8).
- Alternatives: a separate script developers must run before configuring (easy to forget); acquisition via
  FetchContent (runs after `project()`, too late for compiler checks).

### D5. Static C++ runtime in every portable output; the layer keeps it private
Portable executables, test executables, and the layer link libstdc++ and libgcc statically. This is required: every
target distro's system libstdc++ is older than what GCC 15.2 headers emit references to. For the layer, hidden
visibility and `--exclude-libs,ALL` keep the runtime's symbols local, and a linker version script pins the export
surface to the Vulkan loader entry points. The version script applies in every preset, host-native and portable, so
an export regression shows up in daily builds rather than only at release time.
- **Cross-boundary contract:** no C++ standard library type, allocation ownership, or exception crosses the layer's
  loader-facing interface. Exceptions thrown inside the layer are caught inside it.
- Alternatives: ship `libstdc++.so.6` beside the binaries (fails for the layer, since the host process already has its
  own libstdc++ under the same soname); static libc++ (behavior change and an extra runtime build).

### D6. Compatibility gate: one checker used by the portable test suite and by release packaging
A standalone checker inspects ELF dynamic sections, version requirements, and dynamic symbol tables, and applies the
rules in `specs/release/glibc-compat-gate`. The portable preset registers it as a test over the build tree's
target-facing outputs; the deploy script runs it over the staged package.
- **Error policy:** the checker reports every violation (file, symbol or library, version) before exiting non-zero.
- **Reading the ELF fails closed.** "Dynamic" is judged from the section set: an ELF with a dynamic or version-need
  section but no dynamic symbol table is malformed, not static. With extended section numbering (`e_shnum` zero), the
  real count is read from section header 0; a count of zero or one that cannot fit in the file is rejected.
- **Version ceiling:** versions compare as three-component tuples with a missing patch counting as 0, so `GLIBC_2.35.1`
  fails a 2.35 baseline and `GLIBC_2.2.5` passes. A `GLIBC_` name that is not a numeric release (for example
  `GLIBC_ABI_DT_RELR` from `-z pack-relative-relocs`) fails.
- **Layer export surface** counts every symbol another object can bind to: defined global, weak, and GNU-unique
  symbols with default or protected visibility. GNU-unique is the binding static libstdc++ gives template and inline
  statics, the symbols most likely to collide with a game's own C++ runtime.
- **Layer identification:** a file is the layer when its basename or the basename of its resolved path is the layer's
  name, so a symlink alias that survives de-duplication by real path cannot exempt the layer from its rules.
- **Needed-library allowlist** has two tiers: the layer may need only glibc components and the Vulkan loader;
  executables may additionally need wayland-client and xcb. The layer runs inside arbitrary game processes, where an
  extra dependency the target lacks makes the Vulkan loader drop it silently.

### D7. Old-glibc runtime test: execute under the sysroot's glibc 2.35 loader
The test starts binaries through the sysroot's dynamic loader with the library search path set to the sysroot's
library directories. It runs the CI-tagged unit tests, `presentmon --version`, and a minimal probe program that loads
the layer and resolves `vkNegotiateLoaderLayerInterfaceVersion`. The probe exists because the Vulkan loader would
silently drop a layer that fails to load.
- **Confinement is verified, not assumed.** After the given search path, the glibc loader still searches its
  compiled-in system directories and silently satisfies any library the sysroot lacks from the host. A mount or user
  namespace is unavailable on restricted hosts and runners, so the test checks what was actually loaded: (1) the
  loader's `--list` closure of every executable and of the layer, and (2) the loader's `LD_DEBUG=files` trace of each
  started process. The trace logs a `calling init:` record for every loaded object, including one with no
  initializer, init array, or constructor; a regression test loads such a library and feeds the trace to the check's
  parser. The only permitted objects outside the sysroot are the binaries under test and objects inside the build tree
  under test.
- **Coverage is explicit and fails closed.** The `--list` closure covers presentmon, presentbench2, the layer, the
  probe, and the unit and isolated test executables. A missing unit test executable is a failure, not a skipped step.
- **Steps are bounded.** Each step runs in its own session; on timeout the whole process group is killed and the final
  output drain is bounded, so a grandchild holding the pipes cannot hang the run. Failed or timed-out steps report both
  stdout and stderr.
- **Documented exclusion:** the unit test cases that re-execute their own executable through `/proc/self/exe` cannot
  run under an explicit loader launch. They are excluded by tag and still run in the host-loader unit suite.
- Limits: no GPU or display access, so only CI-tagged tests run; the kernel is the build host's; objects loaded only
  by child processes are not seen. The sysroot deliberately lacks the shared `libgcc_s` (D5), which glibc loads on
  demand for thread cancellation and backtraces; a test that reaches those paths would be reported as a confinement
  failure, which is accepted until it occurs.

### D8. Release and installer
- The deploy script configures the portable preset with the tests, the layer probe, and presentbench2 forced on, passes
  the same compiler on every configure (`PMON_DEPLOY_CXX`, for hosts where clang 21 exists only under a versioned
  name), and then verifies the build tree's cache: portable option, portable toolchain file, sysroot GCC installation
  flag, and a recorded `PMON_SYSROOT_CACHE_DIR`. Any missing item fails before building, naming the tree, the setting,
  and the remedy (delete the tree and configure again).
- It runs the gate and the runtime test on the staged binaries, resolving the sysroot with
  `sysroot.py path --cache-dir <recorded dir>`; it never acquires a sysroot. Any failure, including sysroot setup,
  removes staging and produces no archive and no deploy-history entry. Every staged binary comes from the deploy's own
  build; there is no substitution input. Exercising the gate-failure path is a test concern and uses a mechanism that
  cannot produce an archive or a history entry.
- **`MIN_GLIBC` file contract:** at the package root, mode 0644, content `<MAJOR>.<MINOR>\n`, written from the same
  value as `BUILD_INFO.json`'s `minGlibc` and before `manifest.txt` and `SHA256SUMS` are generated, so both list it.
  `BUILD_INFO.json` also records the sysroot manifest digest; existing fields are unchanged.
- **Installer preflight** runs before any prompt or filesystem change, in both install modes, using only shell
  builtins and `getconf`: a missing `MIN_GLIBC` warns and skips (development copies); an existing but unreadable one
  (directory, dangling symlink) is refused as a damaged package; a value not matching `^[0-9]+\.[0-9]+$` is refused as
  malformed; otherwise the host glibc is compared numerically (base 10) and an older or undeterminable glibc is
  refused. `BUILD_INFO.json` is not read.
- Rejected: parsing `BUILD_INFO.json` in the installer (required a hand-rolled JSON scanner in shell and awk to read
  one value the deploy itself writes); substituting the value into the staged `install.sh` (two installers that
  behave differently).
- Packaged docs state the baseline.

### D9. CI
The workflow has two parallel jobs on ubuntu-24.04. Both install clang 21 and lld 21 through
`scripts/ci/install-llvm.sh`, which trusts the LLVM apt repository only through `scripts/ci/keys/apt-llvm-org.asc`
after verifying that the file holds exactly one primary key with the pinned fingerprint; no remote installer script is
downloaded or run. The script has a `--check-key` mode so the verification is testable without root or network.

- **Portable job (`build`):** points the sysroot cache override at a path covered by the Actions cache, keyed by the
  sysroot key from the acquisition tool, and saves the cache as soon as the sysroot is acquired, independent of later
  steps. It installs no `-dev` packages, but it does install the runtime packages the portable test binaries need at
  load time on the host loader (`libvulkan1`, `libwayland-client0`, `libxcb1`). It runs the CI-tagged unit tests, the
  generated-shader and include-boundary checks, the gate, the runtime test, and the host-leakage check. CI acquires
  the sysroot through the same configure path as developers.
- **Host-native job (`build-host`):** builds `clang-release` against the runner's development packages and runs the
  CI-tagged unit tests and script tests, so code paths that compile only against newer host headers keep compiling. It
  acquires no sysroot and runs no portable-only checks.
- The CI unit-test runner discovers `tests/*_test.py` by pattern and fails when it finds none.

### Cross-component error-handling policy
Every component fails closed with a message naming the failing item and the cause: configure (download, digest,
missing tool, unsupported compiler, whitespace in a toolchain path, missing sysroot package), regeneration (index
signature, tool package in the closure), the gate, the runtime test, deploy, the installer, and the CI toolchain
install. Nothing falls back to host headers or libraries.

## Risks / Trade-offs

- [Sysroot integration quirks: multiarch directories, merged-usr layout, absolute symlinks, glibc linker scripts,
  pkg-config prefixes] -> The self-containment check runs before any sysroot is published, and the full tree,
  including FetchContent dependencies, builds before anything else depends on the preset.
- [Two C++ runtimes in one game process] -> Symbols stay local and nothing crosses the boundary (D5); the runtime test
  loads the layer; live validation runs the layer in native and Proton games before release.
- [Static libgcc unwinder inside a shared object] -> Exceptions never cross the layer boundary; covered by the existing
  unit tests that exercise exception paths, run from the portable build.
- [Snapshot services unavailable or retired] -> Per-user and CI caches make outages affect only fresh acquisitions; the
  regeneration tool can repin; a published prebuilt sysroot is the planned fallback.
- [The PPA, Ubuntu archive, or LLVM signing key rotates] -> Regeneration or the CI install fails closed with a
  fingerprint message until the pinned key is replaced after review.
- [Toolchain PPA stops publishing new GCC releases for 22.04] -> Raise the baseline to 24.04 by regenerating the
  manifest; no design change.
- [Future code calls a glibc function newer than 2.35] -> The 2.35 headers do not declare it, so the portable build
  fails at compile time; the gate is the backstop.
- [Each binary grows by about 1 to 2 MB] -> Accepted.
- [The suffix-based operand check misses unusual library names] -> The gate still catches dynamic dependencies; the
  check targets the static-archive case.
- [The minimal closure drops a package something needs indirectly] -> A missing package fails configure, link, or the
  runtime test's confinement check, never silently.
- [A manifest or format-version bump re-downloads every cache once and invalidates portable build trees] -> Accepted
  and documented.
- [Older packages carry only `BUILD_INFO.json`] -> Each package ships its own `install.sh`, so an old package keeps its
  old preflight.

## Migration Plan

1. Land the sysroot, preset, gate, runtime test, and host-leakage check; host presets are unaffected apart from the
   layer export list.
2. Switch the deploy script and installer; the next beta release is the first portable one. Validate it on the Claw.
3. Switch CI to the portable job and add the host-native job.
4. Developers delete `build/portable-release` whenever the sysroot key changes; the next configure downloads once.
5. After the change lands, update out-of-repo developer tooling that assumes release artifacts under `build/clang-release` to use the portable build tree.

Rollback: revert the deploy script and CI to `clang-release`; host presets did not change behavior, so nothing else
needs reverting.

## Future Expansions

- **Published prebuilt sysroot tarball.** The sysroot is an opaque directory keyed by the sysroot key and acquisition
  is a single replaceable step, so a tarball download can slot in without touching the toolchain, gate, or CI.
- **Baseline or GCC upgrades** (for example GCC 16 or Ubuntu 24.04) are manifest regenerations; the single baseline
  definition (D1) propagates automatically.
- **Other architectures** would add a manifest per architecture.

## Open Questions

- Whether the layer's dynamic dependency on `libvulkan.so.1` can be dropped (it imports no loader symbols). Harmless
  either way; the allowlist permits it.
