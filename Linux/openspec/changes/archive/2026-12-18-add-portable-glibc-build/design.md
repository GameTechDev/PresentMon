# Design

## Context

See proposal.md (Why) for the failure and its two causes. Facts measured on the dev box that shape the approach:

- The current release build is host-native: presets only select `clang++`; the system linker, headers, glibc 2.43, and
  GCC 15.2 libstdc++ come from Ubuntu 26.04. No preset uses a toolchain file, sysroot, or `-march` flag.
- Every glibc symbol above 2.35 in the outputs comes from header redirects (C23 `__isoc23_strtol` family and `fmodf` at
  2.38; new default versions of `acosf`, `atan2f`, `sqrtf` at 2.43). The only newer kernel interfaces the code calls
  directly (`memfd_create`, `getrandom`) predate 2.35.
- Every output depends dynamically on GCC 15 libstdc++ (GLIBCXX_3.4.34). The code needs at least libstdc++ 14
  (`std::ranges::to`, heavy `std::format` use) and is developed against 15.2.
- The Vulkan layer already compiles with hidden visibility, links its internal static libraries with
  `--exclude-libs,ALL`, exports only five Vulkan entry points, and imports no Vulkan loader symbols. presentbench2 and
  the unit tests import only Vulkan 1.0/1.1 loader exports.
- Ubuntu 22.04 ships glibc 2.35. The Ubuntu toolchain PPA publishes GCC 13, 14, 15.2, and 16 for 22.04 (and still for
  20.04). Both the Ubuntu archive and the PPA are served by timestamped snapshot services.
- The dev box has clang 21, lld, cmake, ninja, `dpkg-deb`, `ar`, `zstd`, but no docker or podman. CI runs on GitHub's
  ubuntu-24.04 image with clang 19 and the host-native `clang-release` preset.
- `scripts/deploy-presentmon.sh` hardcodes `clang-release`; `run-ci-unit-tests.sh` and `run-integration-tests.sh`
  already accept `--preset`.

## Goals / Non-Goals

**Goals:**
- One configuration (the portable preset) whose outputs run on any x86-64 glibc distro at or above 2.35, built on the
  current dev box with its clang 21.
- Prove runtime loading on the baseline on every portable test run, not only link-time compatibility.
- Zero change to the host-native presets and to the first-time developer experience for them.
- Fail closed everywhere: no silent fallback to host libraries, no release with an unverified binary.

**Non-Goals:**
- Supporting older kernels: the runtime test runs on the build host's kernel, so kernel feature availability on
  targets is not verified by this change.
- A portable Debug preset, portable sanitizer builds, or non-x86-64 architectures.
- Garbage collection of stale cached sysroots (old manifest versions stay in the user cache until removed by hand).
- Updating out-of-repo developer tooling that references `build/clang-release`; see Migration Plan.

## Component Organization

**Component map** (all build-time tooling under the Linux product tree; nothing here is linked into product code
except the layer export list):

| Component | Kind | New/modified | Placement | Responsibility |
|---|---|---|---|---|
| Sysroot manifest | data | new | portable scripts area (`scripts/portable/`) | Pins packages, overlays, snapshot timestamps, and the single glibc baseline (D1, D2) |
| Manifest parser | script library | new | portable scripts area | Parses and validates the manifest; the only reader of its format |
| Acquisition tool | script | new | portable scripts area | Download, verify, unpack, normalize, self-containment check, cache publish, sysroot key and format version (D2, D3) |
| Regeneration tool | maintainer script | new | portable scripts area | Resolves the minimal closure at a snapshot and rewrites the manifest (D2) |
| Portable toolchain | CMake toolchain file | new | `cmake/` | Ensures the sysroot before compiler checks; compiler, lld, find-root and pkg-config confinement, static runtime (D4, D5) |
| Portable preset | CMake presets | modified | `CMakePresets.json` | Selects the toolchain; configure, build, and test presets |
| Layer export list | linker version script | new | beside the Vulkan layer sources | Pins the layer's exports in portable builds (D5) |
| Compatibility gate | script | new | portable scripts area | ELF rules: glibc ceiling, no C++ runtime, two-tier allowlist, layer export surface (D6) |
| Runtime test driver and layer probe | script and test executable | new | portable scripts area; probe under the portable tests directory | Runs outputs under the sysroot loader and checks confinement (D7) |
| Host-leakage check | script | new | portable scripts area | Compile, link, and search-path confinement, registered as a portable test (D4) |
| Portable test registration | CMake test directory | new | portable tests directory, included only when the portable option is on | Registers gate, runtime test, and leakage check with one label |
| Deploy script | script | modified | `scripts/` | Builds the portable preset, runs gate and runtime test on staged files, records baseline (D8) |
| Package installer | script | modified | package scripts | glibc preflight before any change (D8) |
| CI workflow | workflow | modified | repository root `.github/workflows/` | Portable build, checks, sysroot cache (D9) |
| Script tests | test harness | new | `tests/` (Python, CI-tagged script tests) | Hermetic tests for parser, acquisition, gate, confinement parsing, installer preflight |

**Layering and dependency direction.** The manifest parser depends on nothing. The acquisition tool, regeneration
tool, and gate depend on the parser; nothing else reads the manifest directly. The toolchain, the deploy script, and
CI obtain the sysroot path, sysroot key, baseline, and manifest digest only through the acquisition tool's command
interface. The gate, runtime test, and leakage check never acquire or modify a sysroot; they only read one. Product
sources and host presets depend on none of these components; the portable option is the only switch, and host presets
never include the toolchain or the portable test directory.

**Ownership.** The acquisition tool owns the cache directory, its lock, staging directories, published entries, and
validity markers; published entries are read-only to everyone else. The manifest owns the baseline value. The build
tree owns all build outputs; the deploy script owns the staging directory, `dist/`, and the deploy history.

**Interfaces.** Acquisition tool: prints exactly one value on stdout (sysroot root path, key, digest, or a header
value), diagnostics on stderr, non-zero exit naming the failing item. Gate, runtime test, and leakage check: take paths
as arguments, print one line per violation, exit non-zero after reporting all violations. Installer preflight: reads
`BUILD_INFO.json` from the package root.

**Left to the plan:** how the regeneration tool computes the minimal closure; file split inside the scripts; the
mechanism the deploy failure-path test uses; exact command-line options and messages.

## Forces and Tensions

- **Breadth versus friction.** A lower baseline reaches more distros but needs an old sysroot; every extra
  prerequisite (container runtime, sudo, distro package manager) costs adoption. Resolved by making the sysroot a pure
  download-and-unpack of pinned files.
- **Test what you ship versus keep the default flow untouched.** Shipping a different configuration than developers
  test daily risks surprises; forcing the sysroot on everyone adds friction. Resolved by keeping host presets as the
  daily flow while CI and releases use the portable preset and run the full portable test suite.
- **Isolation inside foreign processes versus size and simplicity.** The layer runs inside games that carry their own
  C++ runtime; a private static runtime avoids version clashes but grows every binary and puts a second C++ runtime in
  the process. Accepted, because dynamic libstdc++ cannot work on targets older than GCC 15.
- **Reproducibility versus freshness.** Pinned snapshots never drift, but upgrades become deliberate manifest bumps.
- **Link-time proof versus runtime proof.** Host tests run on glibc 2.43 and cannot see runtime failures on older
  glibc; a real old-glibc environment is normally a VM or container. Resolved by running binaries under the
  sysroot's own glibc 2.35 loader.

## Alternatives Considered

Ranked against the chosen approach (host clang 21 + lld against a pinned Ubuntu 22.04 sysroot assembled from snapshot
packages without containers):

1. **Same sysroot, produced by a container (podman or docker) running Ubuntu 22.04 and apt.** Closest runner-up; the
   output is identical. Lost because no container runtime is installed on the dev box (installing one needs sudo),
   every developer and CI job would need one, it still needs snapshot pinning to be reproducible, and its only
   advantage (apt resolving dependencies when the package list changes) is covered by the maintainer regeneration tool.
2. **Build releases in an Ubuntu 22.04 environment** (CI runner or container) with clang from apt.llvm.org. Lost
   because it abandons the dev box as the release builder and the locally tested binaries would differ from shipped
   ones.
3. **Zig's `cc` with glibc version targeting.** Lost because it replaces both the compiler and the C++ standard library
   (libc++), changing `std::format` and other library behavior across a large codebase.
4. **Symbol-version pinning on the host toolchain** (`.symver` headers, disabling C23 redirects) plus static host
   libstdc++. Rejected: the host `libstdc++.a` itself references post-2.35 glibc symbols, so this degenerates into
   chasing individual symbols on every toolchain update.

## Decisions

### D1. Baseline: glibc 2.35, Ubuntu 22.04 sysroot, GCC 15.2 libstdc++
C++ language features come from clang 21 for every option; library features come from the libstdc++ the sysroot can
supply. Ubuntu 22.04 is the oldest base with a pinned GCC 15.2 (and later 16) libstdc++ available, so it matches
today's features while reaching Ubuntu 22.04+, Debian 12+, Arch, CachyOS, Bazzite, and SteamOS.
- Debian 12 (2.36): only GCC 12 libstdc++; today's code would not compile.
- Ubuntu 24.04 (2.39): same features, fewer distros.
- glibc 2.41: Debian 13 tops out at GCC 14; Ubuntu 25.04 is end of life.

The baseline value is defined once, alongside the manifest, and consumed by the toolchain, the gate, the package
metadata, and the installer; no component hardcodes its own copy.

### D2. Sysroot acquisition: pinned package manifest, rootless download and unpack
The sysroot is the union of a pinned set of Ubuntu 22.04 and toolchain-PPA `.deb` packages, listed in a
version-controlled, line-oriented manifest (per package: name, version, SHA-256, snapshot URL; plus a header recording
the snapshot timestamps and the glibc baseline). Acquisition downloads each package, verifies its digest, unpacks it
with `dpkg-deb` or `ar` plus `tar`, then normalizes the tree so it is self-contained: absolute symlinks are rewritten to
stay inside the sysroot, every GNU ld linker script is rewritten regardless of its file name (glibc ships scripts named
`.so` and `.a`, for example `libm.a`), and symlinks left dangling by deliberately excluded packages (for example the
`libstdc++.so` development link whose shared runtime is excluded by D5) are removed. The self-containment check
enforces the same three properties, so a dangling link or an absolute linker-script path under any name fails
acquisition. A `.deb` is only an archive, so build hosts of any distro work.

**Minimal closure.** Only development files needed to compile and link are pinned, plus the runtime glibc, Vulkan
loader, wayland, xcb, and libdecor libraries the old-glibc runtime test executes against, plus the library packages
those need at link time or for pkg-config resolution (for example a `Requires.private` dependency such as libffi).
Everything else that apt's install closure pulls in is excluded: sanitizer and other GCC runtimes not used by the static
link, interpreters (python, perl), package-management and archiving tools (dpkg, debconf, tar), build-time programs
the host supplies (wayland-scanner, rpcgen), and the dependencies of all of those. A closure resolved against an empty
package database otherwise drags in the whole essential set (the first committed manifest pinned 77 packages,
including python3, perl-base, dpkg, tar, ICU, OpenSSL, and Kerberos, for a 181 MB sysroot). The regeneration tool
owns this rule: it produces the minimal closure, records nothing outside it, and fails regeneration when the resulting
closure contains an interpreter, package-management tool, or archiver, so a later repin cannot silently reintroduce
them. Acceptance is behavioral: the full portable build, test suite, gate, runtime test, and host-leakage check pass
against the minimal sysroot.

The 22.04 kernel UAPI headers (`linux-libc-dev`, 5.15) predate interfaces the product uses (`drm/xe_drm.h`, kernel 6.8).
The manifest therefore supports **overlay packages**: a package pinned like any other (name, version, SHA-256, snapshot
URL) but never unpacked wholesale. A header line per overlay names the package, one file inside it, and a destination
under the sysroot's `usr/include`; acquisition extracts only those files, after all regular packages, and fails if the
destination already exists (overlays are strictly additive, so a base package that later provides the file forces the
overlay to be removed on purpose). The initial overlay takes only `drm/xe_drm.h` from the jammy-updates
`linux-hwe-6.8-headers` package; the 5.15 `drm/drm.h` it includes is sufficient (verified by compiling the product's
use). The overlay file is MIT-licensed kernel UAPI, lives only in the user cache, and is not shipped in release
packages.
- Alternatives: vendoring `xe_drm.h` into the repository (drift from the pinned snapshot model, a non-ASCII copyright
  line that the repository's ASCII-only rule would force an edit of, and a separate include path outside the sysroot);
  replacing `linux-libc-dev` with the HWE header package (raw kernel source tree headers, not an installed UAPI tree, and
  far larger blast radius); using the host's `/usr/include` (host leakage, forbidden by the portable-preset spec).

A maintainer-only regeneration tool resolves the dependency closure from a short list of top-level packages using
unprivileged apt with a private configuration pointed at the snapshot, then rewrites the manifest. Consumers never run
it.
- Alternatives: container-built sysroot (see Alternatives Considered 1); `mmdebstrap --mode=unshare` (rootless but not
  installed by default and Debian-only); prebuilt sysroot tarball (non-goal).

### D3. Sysroot cache: per-user, keyed by manifest digest, immutable, atomically published
- **Ownership and lifetime:** the cache directory (default under the user's XDG cache, overridable) owns published
  sysroots. A published sysroot is immutable; builds only read it. Each sysroot lives in a directory named by the
  **sysroot key**: a digest over the manifest bytes and an acquisition format version. The format version is a single
  constant owned by the acquisition tool and bumped whenever a change to unpacking, normalization, or verification
  would produce a different tree from the same manifest. Manifests and format versions coexist, and a change in either
  selects a fresh directory, so a normalization fix reaches every cache instead of being masked by an entry published
  by older code. The validity marker records the key. Every consumer that names the sysroot (the toolchain, the deploy
  script, the CI cache key) obtains the key from the acquisition tool rather than hashing the manifest itself.
- **Synchronization:** acquisition takes an exclusive file lock on the cache entry, unpacks into a private staging
  directory, verifies self-containment, writes a validity marker, and renames the staging directory into place.
  Readers accept only a directory with a valid marker for the exact digest. Waiters re-check after acquiring the lock,
  so concurrent configures download once. Interrupted acquisitions leave only staging debris, which the next
  acquisition discards.
- Alternative: repo-local cache under the already-gitignored `Linux/.cache/`. Lost because each worktree (used by
  parallel runs) would download its own copy.

### D4. Toolchain integration: toolchain file selected by the portable preset, acquisition before `project()`
The portable preset selects a CMake toolchain file. The toolchain file ensures the sysroot exists (acquiring it if
needed) before any compiler check runs, then configures the host clang (major version 21 or newer) with the sysroot
and with the GCC 15.2 installation inside the sysroot as its GCC installation, and lld as the linker. CMake's
find-root rules resolve programs from the host and libraries, headers, and packages only from the sysroot; pkg-config
is confined to the sysroot's package directories.
- **Leakage is checked continuously, not once.** A host-leakage check is registered as a test of the portable preset
  only (next to the gate and runtime test, same label). It fails when compile or link commands, the compiler's include
  search list, or the startup files and runtime libraries the link uses refer to anything outside the sysroot, the
  source tree, the build tree, and the compiler's resource directory. It also fails when any compile command names the
  sysroot's own system include directory explicitly (`-I` or `-isystem`, in any spelling that resolves to it), because
  that breaks libstdc++'s `#include_next` and signals a stale compiler probe.
- A manifest change makes an existing portable build tree fail its next configure with an instruction to delete the
  tree (its cached compiler probe names the old sysroot). This is intended fail-closed behavior and is documented in
  the developer docs rather than automated.
- **The compiler is part of the tree's identity.** The presets pin the compiler (`clang++`) as a cache variable. A tree
  configured with a different compiler on the command line (needed where Clang 21 exists only under a versioned name,
  as on the CI runner) stays valid only while every later configure passes the same compiler. A configure that
  supplies a different one, including the bare preset, makes CMake discard the whole cache and reconfigure with only
  the compiler: the toolchain file, the portable option, and every other preset or command-line value are lost, and
  configure still exits 0. The project's own configure cannot detect this, because the preset's intent is
  gone after the discard. Release trees are therefore configured with the preset's compiler only, and the deploy
  verifies the configuration it gets (D8).
- Alternatives: a separate script developers must run before configuring (extra step, easy to forget); acquisition
  via FetchContent (runs after `project()`, too late for compiler checks).

### D5. Static C++ runtime in every portable output; the layer keeps it private
Portable executables, test executables, and the layer link libstdc++ and libgcc statically. This is required, not
optional: every target distro's system libstdc++ is older than what GCC 15.2 headers emit references to. For the
layer, the existing hidden visibility and `--exclude-libs,ALL` keep the runtime's symbols local; an explicit export
list additionally pins the export surface to the Vulkan loader entry points.
- **Cross-boundary contract:** no C++ standard library type, allocation ownership, or exception crosses the layer's
  loader-facing interface (unchanged from today; the recorder talks to the layer only over IPC wire formats).
  Exceptions thrown inside the layer are caught inside it.
- Alternatives: ship `libstdc++.so.6` beside the binaries (fails for the layer, since the host process already has its
  own libstdc++ loaded under the same soname); static libc++ (behavior change and an extra runtime build).

### D6. Compatibility gate: one checker used by the portable test suite and by release packaging
A standalone checker inspects ELF dynamic sections, version requirements, and dynamic symbol tables with tools
present on every build host, and applies the rules in `specs/release/glibc-compat-gate`. The portable preset registers
it as a test over the build tree's target-facing outputs; the deploy script runs it over the staged package.
- **Error policy:** the checker reports every violation (file, symbol or library, version) before exiting non-zero,
  so one run shows the whole problem.
- **Layer export surface** counts every symbol another object can bind to: defined global, weak, and GNU-unique
  symbols with default or protected visibility. GNU-unique is the binding static libstdc++ gives template and inline
  statics, the symbols most likely to collide with a game's own C++ runtime, so the gate must not skip it.
- **Needed-library allowlist** has two tiers: the layer may need only glibc components and the Vulkan loader;
  executables may additionally need wayland-client, xcb, and libdecor. The layer runs inside arbitrary game processes,
  where an extra dependency that the target lacks makes the Vulkan loader drop it silently.

### D7. Old-glibc runtime test: execute under the sysroot's glibc 2.35 loader
The test starts binaries through the sysroot's dynamic loader with the library search path set to the sysroot's library
directories, so glibc, libm, and the graphics client libraries are all the 22.04 versions. It runs the CI-tagged unit
tests, `presentmon --version`, and a minimal probe program built by the portable preset that loads the layer and
resolves `vkNegotiateLoaderLayerInterfaceVersion`. The probe exists because the layer's real loader (the Vulkan loader)
would silently drop a layer that fails to load, which is exactly the failure being guarded against.
- **Confinement is verified, not assumed.** The glibc loader does not confine lookup to the search path it is given:
  after that path it still searches its compiled-in system directories and silently satisfies any library the sysroot
  lacks from the host (spike S4: a host library was loaded from `/lib/x86_64-linux-gnu` with exit status 0). The only
  loader-level way to prevent this is a mount or user namespace, which is unavailable on restricted hosts and runners,
  so the test instead checks what was actually loaded and fails if any shared object came from outside the sysroot:
  (1) the loader's own dependency listing (`--list`) of every executable and of the layer, which covers the complete
  needed-library closure, and (2) the loader's debug trace (`LD_DEBUG=files`, written to a private file per step) of
  each started process, which covers objects loaded at run time. The only permitted objects outside the sysroot are
  the binaries under test and objects inside the build tree under test (the unit tests load the layer from the build
  tree); a host library never lives there. The check inspects only the process the test started, not children it
  spawns.
- **Coverage is explicit and fails closed.** The `--list` closure covers presentmon, presentbench2, the layer, the
  probe, and the unit and isolated test executables. When the test is given a build tree, a missing unit test
  executable is a failure, not a skipped step, so a renamed target cannot turn the test into a silent pass.
- **Documented exclusion:** the unit test cases that re-execute their own executable through `/proc/self/exe` (the
  framework-log cases) cannot run under an explicit loader launch, where that path names the loader. They are excluded
  from the runtime test by tag and still run in the host-loader unit suite. No other CI-tagged case is excluded.
- Limits: no GPU or display access, so only CI-tagged tests run; the kernel is the build host's; objects loaded at run
  time without an initializer, or only by child processes, are not seen by the trace (the needed-library allowlist in
  the gate and the `--list` closure still bound the static dependencies). The sysroot deliberately lacks the shared
  `libgcc_s` (D5), which glibc loads on demand for thread cancellation and backtraces; a test that reaches those paths
  would be reported as a confinement failure, which is accepted until it occurs.

### D8. Release and installer
- The deploy script builds the portable preset, runs the gate and the runtime test on the staged binaries, and only
  then creates the archive and the deploy-history entry. Every staged binary comes from the build tree the deploy just
  built; there is no input that substitutes another binary into a release. Exercising the gate-failure path is a test
  concern and uses a mechanism that cannot produce an archive or a deploy-history entry under any outcome.
- **The deploy builds only from a verified portable configuration.** After its preset configure and before building,
  the deploy checks the build tree's cache for the portable option, the portable toolchain file, and the sysroot GCC
  installation flag, and otherwise fails naming the tree, the missing setting, and the remedy (delete the tree and
  configure it with the plain preset). This turns the silent cache discard of D4 into an immediate, named failure
  instead of host-header compile errors or a host build that only the gate would reject.
- `BUILD_INFO.json` gains the minimum glibc version and the sysroot manifest digest; existing fields are unchanged.
- The installer reads the baseline from `BUILD_INFO.json` and checks the host glibc before any filesystem change. A
  package without `BUILD_INFO.json` (development copies) skips the preflight with a warning. A package whose
  `BUILD_INFO.json` exists but cannot be read, lacks the baseline, or records a malformed baseline is refused: every
  package the deploy script produces records the baseline, so those states mean a damaged package. Reading the
  baseline must not depend on an interpreter the target may lack.
- Packaged docs state the baseline.

### D9. CI
The existing job switches to the portable preset with clang 21 and lld 21 from apt.llvm.org on the ubuntu-24.04
runner, points the sysroot cache override at a path covered by the Actions cache (keyed by the sysroot key from D3,
obtained from the acquisition tool), and runs the CI-tagged unit tests, the generated-shader and include-boundary
checks, the gate, the runtime test, and the host-leakage check. CI acquires the sysroot through the same configure
path as developers; there is no CI-only sysroot logic. The cache is saved as soon as the sysroot has been acquired,
independent of whether later build or test steps pass, so a red run does not force the next run to download again.

The runner installs no `-dev` packages (the sysroot supplies headers and link libraries), but it does install the
runtime packages for the shared libraries the portable test binaries need at load time (`libvulkan1`,
`libwayland-client0`, `libxcb1`, `libdecor-0-0`). Portable binaries run on the host loader by design (D4: the toolchain
is not a cross toolchain), and those four libraries are allowed `DT_NEEDED` entries that resolve only from host paths;
building links the tests against the sysroot copies, but `catch_discover_tests` and the CI-tagged unit test step then
execute the freshly linked binaries on the runner. The old-glibc runtime test is unaffected: it resolves the same
libraries from the sysroot. Test discovery stays post-build, identical to host presets; there is no portable-only
discovery mode and no loader wrapper for ordinary test runs.

### Cross-component error-handling policy
Every component fails closed with a message naming the failing item and the cause: configure (download, digest,
missing tool, unsupported compiler, missing sysroot package), the gate, the runtime test, deploy, and the installer.
Nothing falls back to host headers or libraries.

## Risks / Trade-offs

- [Sysroot integration quirks: multiarch directories, merged-usr layout, absolute symlinks, glibc linker scripts,
  pkg-config prefixes] -> Group 1 verifies self-containment on its own; group 2 builds the whole tree, including
  FetchContent dependencies, before anything else depends on the preset.
- [Two C++ runtimes in one game process (the game's libstdc++ and the layer's static copy)] -> Symbols stay local and
  nothing crosses the boundary (D5); the runtime test loads the layer; live validation runs the layer in native and
  Proton games before release.
- [Static libgcc unwinder inside a shared object] -> Exceptions never cross the layer boundary; unwinding finds the
  layer's own frames through the standard program-header lookup. Covered by the existing unit tests that exercise
  exception paths, run from the portable build.
- [Snapshot services unavailable or retired] -> Per-user and CI caches make outages affect only fresh acquisitions; the
  regeneration tool can repin; a published prebuilt sysroot is the planned fallback (Future Expansions).
- [Toolchain PPA stops publishing new GCC releases for 22.04] -> Raise the baseline to 24.04 by regenerating the
  manifest; no design change.
- [Host tests only prove forward compatibility] -> Runtime test under the glibc 2.35 loader; a manual run on the
  SteamOS Claw closes out the change.
- [Future code calls a glibc function newer than 2.35] -> The 2.35 headers do not declare it, so the portable build
  fails at compile time; the gate is the backstop. Linux-only interfaces can use raw system calls.
- [Each binary grows by about 1 to 2 MB] -> Accepted.
- [Developers only build host presets, so portable-only breakage surfaces in CI] -> Accepted; CI runs the portable
  preset on every push and pull request.
- [The minimal closure drops a package something needs indirectly, for example a pkg-config `Requires.private`
  dependency or a library a runtime-test binary loads] -> Acceptance is the full portable build, test suite, gate,
  runtime test, and leakage check on the regenerated sysroot; a missing package fails configure, link, or the runtime
  test's confinement check, never silently.
- [Bumping the format version or the manifest re-downloads every cache once and invalidates existing portable build
  trees] -> Accepted; group 8's two changes land together so the re-download happens once.

## Migration Plan

1. Land the sysroot, preset, gate, and runtime test; host presets and current releases are unaffected.
2. Switch the deploy script and installer; the next beta release is the first portable one. Validate it on the Claw.
3. Switch CI.
4. Review follow-ups (groups 7-10) land before the change is archived; the minimal-sysroot release replaces the first
   portable beta for the Claw re-check.
5. After the change lands, update out-of-repo developer tooling that assumes release artifacts under `build/clang-release` to use the portable build tree.

Rollback: revert the deploy script and CI to `clang-release`; host presets were never changed, so nothing else needs
reverting.

## Future Expansions

- **Published prebuilt sysroot tarball** (deferred by the user). The sysroot is an opaque directory keyed by manifest
  digest and acquisition is a single replaceable step, so a tarball download can slot in without touching the
  toolchain, gate, or CI.
- **Baseline or GCC upgrades** (for example GCC 16 or Ubuntu 24.04) are manifest regenerations; the single baseline
  definition (D1) propagates automatically.
- **Other architectures** would add a manifest per architecture; nothing here assumes one manifest beyond x86-64 today.

## Sequencing Rationale

1. **Sysroot first**: everything depends on it, it is verifiable on its own (versions, self-containment,
   reproducibility, concurrency), and it retires the first half of the biggest risk.
2. **Portable preset second**: builds the whole tree against the sysroot and passes unit and integration tests on the
   host, retiring the integration risk before any consumer depends on it.
3. **Gate and runtime test third**: they inspect and execute portable outputs, so they need group 2; landing them
   before release changes means the release switch is gated from its first run.
4. **Release and installer fourth**: they consume the preset, the gate, and the runtime test.
5. **CI last**: CI flips once the local path is proven end to end, and it depends on the gate and runtime test
   existing.
6. **Target validation**: a manual run of the first portable release on the Claw and the live validation targets.

Review follow-up groups (after the first implementation pass; groups 1-6 are complete):

7. **Harden the guards first**: gate, runtime test, and host-leakage registration. They must be stronger before the
   sysroot they guard changes, so group 8 is verified by the hardened checks.
8. **Minimal sysroot and acquisition format**: regenerated minimal manifest, sysroot key with format version,
   normalization and self-containment fixes. One combined sysroot change, so caches re-download once.
9. **Release, installer, and CI hardening**: installer fail-closed preflight, deploy substitution removal, CI cache key
   from the acquisition tool and early cache save, docs. Depends on group 8 for the sysroot key.
10. **Re-validation**: portable package rebuilt from the minimal sysroot, live validation, and the user-side CI and
    Claw re-checks.

## Open Questions

- Whether the layer's dynamic dependency on `libvulkan.so.1` can be dropped (it imports no loader symbols). Harmless
  either way; the allowlist permits it.
- The exact set of legacy glibc split libraries kept in the allowlist (libpthread, libdl, librt are merged into libc
  since 2.34, so portable outputs should not need them).
