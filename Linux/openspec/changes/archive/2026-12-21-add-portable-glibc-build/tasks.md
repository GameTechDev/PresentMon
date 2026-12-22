# Tasks

## 1. Pinned baseline sysroot and rootless acquisition

- [x] 1.1 Add the maintainer manifest regeneration tool (unprivileged apt with a private configuration against the Ubuntu 22.04 archive snapshot and the toolchain PPA snapshot, indexes verified against pinned keys in `scripts/portable/keys/`, exclusions applied inside the minimal-closure computation, failure on an interpreter, package-management tool, or archiver in the closure); verify it regenerates the committed manifest byte-identically, writes no manifest when an index fails verification, and fails naming the package when a tool package is forced into the closure
- [x] 1.2 Commit the minimal manifest (glibc 2.35, Linux UAPI headers, GCC 15.2 libstdc++ and libgcc dev files, Vulkan loader, wayland-client, and xcb dev and runtime closure; no libdecor, interpreters, or packaging tools) with a `drm/xe_drm.h` overlay from `linux-hwe-6.8-headers`; verify every entry downloads and matches its digest
- [x] 1.3 Implement acquisition (download with bounded retry of transient failures and truncated responses and no retry of permanent client errors, digest verification, unpack with `dpkg-deb` or `ar` plus `tar`, additive overlay extraction, normalization of symlinks and linker scripts of any name, removal of dangling links, staging plus atomic publish with a validity marker, exclusive lock, per-user cache keyed by the sysroot key with a location override); verify acquiring into an empty cache yields a sysroot reporting glibc 2.35 and GCC 15.2 and containing `usr/include/drm/xe_drm.h`
- [x] 1.4 Add the self-containment check (symlinks resolved through directory links, linker scripts of any name, dangling links, pkg-config variable expansion, missing or non-directory root); verify a fresh sysroot passes and fixture tests fail for each violation
- [x] 1.5 Add automated tests for acquisition failure and concurrency: digest mismatch, missing extractor, 404 without retry, truncated and incomplete responses retried, interrupted acquisition discarded, concurrent acquisitions download once, repeated acquisitions identical, format-version bump selects a new entry, malformed overlays rejected
- [x] 1.6 Verify no host preset triggers acquisition (`cmake --preset clang-debug` with the cache override pointed at an empty directory leaves it empty)

## 2. Portable release preset with static C++ runtime

- [x] 2.1 Add the portable toolchain file (ensures the sysroot before compiler checks; host clang 21 with the sysroot and its GCC 15.2 installation; lld; `python3` only; programs from the host, libraries, headers, and pkg-config packages from the sysroot only; explicit errors for missing lld, an unsupported clang, or whitespace in a toolchain path) and verify each error message
- [x] 2.2 Record `PMON_SYSROOT_CACHE_DIR` in each portable tree's cache on every configure, warn when the environment differs, and add the manifest and `sysroot.py` to the configure dependencies; verify a one-shot override survives a reconfigure without it, a differing environment warns naming both directories, an untyped command-line value is recorded as `PATH`, and touching `sysroot.py` reruns configure
- [x] 2.3 Add the portable configure, build, and test presets and verify every product, tool, and test target builds with warnings as errors
- [x] 2.4 Link libstdc++ and libgcc statically into every portable output and apply the layer export list in every preset; verify no portable output needs libstdc++ or libgcc_s, and the gate's layer-surface rule passes on portable, host-native, and sanitizer builds
- [x] 2.5 Verify portable outputs behave like host-native ones: `ctest --preset portable-release -L unit`, `./scripts/run-ci-unit-tests.sh --preset portable-release`, and `./scripts/run-integration-tests.sh --preset portable-release` pass
- [x] 2.6 Verify host-native presets are unchanged: `clang-debug`, `clang-release`, `clang-asan`, and `clang-tsan` configure and build against host headers and libraries, and their unit tests pass
- [x] 2.7 Document the portable preset in `docs/COMPILERS.md` (purpose, measured package count and download size, cache location, key, and per-tree pinning, deleting a tree after a key change, repeating a compiler override on every configure, sanitizers host-only)

## 3. Compatibility gate, runtime test, and host-leakage check

- [x] 3.1 Implement the compatibility gate (three-component glibc ceiling and non-numeric `GLIBC_` names, no C++ runtime dependency, two-tier needed-library allowlist without libdecor, layer export surface including GNU-unique and protected symbols, layer identified by its own or resolved name, malformed-dynamic and extended-section-numbering handling, all violations reported); verify it fails on the old host-native layer (GLIBC_2.43, GLIBCXX_3.4.34) and passes on portable outputs
- [x] 3.2 Add fixture tests for every gate rule and verify each fails on a violating fixture and passes on a compliant one
- [x] 3.3 Build the layer-load probe and implement the old-glibc runtime test (CI-tagged unit tests, `presentmon --version`, and the probe under the sysroot's glibc 2.35 loader; `--list` closure of presentmon, presentbench2, the layer, the probe, and the unit and isolated tests; `LD_DEBUG=files` confinement; process-group timeouts with a bounded drain; stdout and stderr reported for failed steps; failure when the unit test executable is missing); verify it passes on the portable build, fails on the host-native layer with the loader's error, fails naming the host path for a library only the host provides, and that a library without an initializer appears in the parsed trace
- [x] 3.4 Implement the host-leakage check (symlink-resolved paths, search directories, `--gcc-install-dir`, absolute library and object operands, `-Wl,` and `-Xlinker` forwarding, explicit sysroot `usr/include`, escaping `-iwithsysroot`); verify hermetic tests fail naming each offender and the check passes on a clean portable tree
- [x] 3.5 Register the gate, runtime test, and leakage check only in the portable test preset; verify `ctest --preset portable-release -L portable` runs and passes them and `ctest --preset clang-debug -N` lists none

## 4. Portable releases, baseline metadata, and installer preflight

- [x] 4.1 Switch `scripts/deploy-presentmon.sh` to the portable preset with tests, probe, and presentbench2 forced on and `PMON_DEPLOY_CXX` passed on every configure; verify the portable configuration (including the recorded cache directory) before building; run the gate and runtime test on the staged binaries against the recorded sysroot without acquiring; remove any binary substitution input; verify with hermetic tests that each missing setting stops before the build, a non-compliant binary or sysroot setup failure produces no tarball, no history entry, and no staging, and a real deploy produces a tarball
- [x] 4.2 Write `MIN_GLIBC` and record `minGlibc` and the manifest digest in `BUILD_INFO.json`; verify a produced package contains `MIN_GLIBC` with `2.35` and both files are listed in `manifest.txt` and `SHA256SUMS`
- [x] 4.3 Add the `MIN_GLIBC` preflight to `scripts/package/install.sh`; verify with automated tests: missing file warns and skips, directory and dangling symlink refused as unreadable, malformed values refused, older and non-glibc hosts refused with no file changes and no sudo call, current host proceeds, leading zeros compared in base 10, a host without python still checks, and `BUILD_INFO.json` does not affect the verdict
- [x] 4.4 State the glibc 2.35 baseline and example distributions in `docs/QUICKSTART.md` and `docs/USER_GUIDE.md`, and update the release section of `README.md`

## 5. CI

- [x] 5.1 Add `scripts/ci/install-llvm.sh` and the committed LLVM apt key with a pinned fingerprint; verify with `tests/install_llvm_test.py` that a swapped key or a file with two primary keys fails `--check-key`
- [x] 5.2 Switch the `build` job to the portable preset with clang 21 and lld 21 from the installer script, the sysroot cache keyed by the sysroot key and saved right after acquisition, and steps for the CI-tagged unit tests, shader and include-boundary checks, the gate, the runtime test, and the host-leakage check
- [x] 5.3 Add the `build-host` job (host-native `clang-release`, CI-tagged unit tests and script tests, no sysroot) and make `run-ci-unit-tests.sh` discover `tests/*_test.py` by pattern, failing when none are found
- [x] 5.4 Update the CI description in `README.md` to name both jobs and the checks they run

## 6. Target validation

- [x] 6.1 Run the live validation targets (PresentBench2 Wayland and XCB, plus CS2 and a Proton title) with a portable release package and verify captures produce frames and the layer connects
- [x] 6.2 (user) Push and verify both CI jobs pass, a second run with an unchanged sysroot key restores the sysroot from cache, and a run that fails after acquisition still leaves a restorable cache
- [x] 6.3 (user) Install the portable package on the SteamOS MSI Claw (glibc 2.41) and verify the Vulkan loader loads the layer and a capture reports a connected graphics runtime with frame data

## Workflow follow-up

- Update out-of-repo developer tooling that assumes release artifacts under `build/clang-release` to the portable build tree.
