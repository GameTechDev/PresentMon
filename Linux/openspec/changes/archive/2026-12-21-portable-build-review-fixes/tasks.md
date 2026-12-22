# Tasks

## 1. Small CMake and script fixes (D6, D7, D8, D9)

- [x] 1.1 Append `scripts/portable/sysroot.py` to `CMAKE_CONFIGURE_DEPENDS` in the top-level `PMON_PORTABLE` block (D6); verify `touch scripts/portable/sysroot.py && cmake --build --preset portable-release` prints `Re-running CMake` before compiling
- [x] 1.2 Restrict the toolchain's python lookup to `python3` (D7); verify `cmake --preset portable-release` still configures and `grep -n 'NAMES python3 python' cmake/PmonPortableToolchain.cmake` finds nothing
- [x] 1.3 Replace the hardcoded script-test list in `scripts/run-ci-unit-tests.sh` with the `tests/*_test.py` glob and the no-match failure (D8); verify `./scripts/run-ci-unit-tests.sh --preset portable-release` logs the same eight `*_test.py` names as before and passes, and that a copy of the script pointed at a repo root without `tests/*_test.py` exits 1 with `no tests/*_test.py script tests found`
- [x] 1.4 Make `check-host-leakage.py` take the GCC installation directory from `sysroot.GCC_RELEASE_DIR`, and add the `sys.path` insertion to `tests/host_leakage_test.py` (D9); verify `python3 tests/host_leakage_test.py` passes and `ctest --test-dir build/portable-release -R PortableHostLeakage --output-on-failure` passes

## 2. Build-tree-pinned sysroot cache directory (D1)

- [x] 2.1 Implement the toolchain behavior of D1 (record `PMON_SYSROOT_CACHE_DIR` as a `PATH` cache variable, pass `--cache-dir` from it, warn on a differing environment, export `ENV{PMON_SYSROOT_CACHE_DIR}` for scratch projects); verify with a scratch tree: `PMON_SYSROOT_CACHE_DIR=/tmp/pmon-pin-a cmake --preset portable-release -B build/portable-pin-check` succeeds; `grep -x 'PMON_SYSROOT_CACHE_DIR:PATH=/tmp/pmon-pin-a' build/portable-pin-check/CMakeCache.txt` matches; `env -u PMON_SYSROOT_CACHE_DIR cmake build/portable-pin-check` succeeds without a sysroot download line; `PMON_SYSROOT_CACHE_DIR=/tmp/pmon-pin-b cmake build/portable-pin-check` succeeds and prints the D1 warning naming both directories; then remove `build/portable-pin-check`, `/tmp/pmon-pin-a` and `/tmp/pmon-pin-b`
- [x] 2.2 Verify migration of an existing tree: `cmake --preset portable-release` on the existing `build/portable-release` records `PMON_SYSROOT_CACHE_DIR` with the default cache directory and configures without a download (check with `grep '^PMON_SYSROOT_CACHE_DIR:PATH=' build/portable-release/CMakeCache.txt`)
- [x] 2.3 Implement the deploy side of D1 (fifth `portable_problem`, `sysroot.py path --cache-dir` from the cache line). In `tests/deploy_gate_failure_test.py`, add the `PMON_SYSROOT_CACHE_DIR:PATH=` line to `_portable_cache`, add a missing-line case to `test_non_portable_configuration_stops_before_build` expecting `PMON_SYSROOT_CACHE_DIR is not recorded`, and add a test in which a stub `sysroot.py` logs its arguments and exits 1 while the deploy runs with `PMON_SYSROOT_CACHE_DIR` set to another directory; the test asserts the log holds `path --cache-dir <recorded dir>`. Verify `python3 tests/deploy_gate_failure_test.py` passes
- [x] 2.4 Update `docs/COMPILERS.md` (cache location paragraph and the versioned-compiler note) to say a tree records its cache directory on first configure, that later environment values are ignored with a warning, and that moving a tree to another cache needs a fresh tree; verify the documented one-shot example still matches the behavior checked in 2.1
- [x] 2.5 Record the cache directory as a forced `PATH` entry on every configure (D1 step 3, review round 5); verify that `cmake --preset portable-release -B <scratch> -DPMON_SYSROOT_CACHE_DIR=<cache dir>` leaves `PMON_SYSROOT_CACHE_DIR:PATH=<cache dir>` in `CMakeCache.txt` and that a reconfigure and a configure without the option keep a `PATH` entry

## 3. MIN_GLIBC baseline file (D2)

- [x] 3.1 Make the deploy write `MIN_GLIBC` (D2 file contract) before `manifest.txt` and `SHA256SUMS`, and add a static assertion to `tests/deploy_gate_failure_test.py` that the script writes `"${stage_dir}/MIN_GLIBC"` from `min_glibc`; verify `python3 tests/deploy_gate_failure_test.py` passes
- [x] 3.2 Replace the JSON preflight in `scripts/package/install.sh` with the D2 `MIN_GLIBC` preflight, removing `json_structure_ok` and `top_level_values`; verify `grep -nE 'json_structure_ok|top_level_values|minGlibc' scripts/package/install.sh` finds nothing
- [x] 3.3 Rewrite `tests/install_preflight_test.py` around `MIN_GLIBC`. Keep the host-version cases (older refused in install and portable mode, numeric minor comparison, non-glibc refused, current and exact baseline proceed, no-python). Replace the JSON cases with: missing file warns and skips; directory and dangling symlink refused as unreadable; empty, `2`, `2.35.1`, `abc`, ` 2.35`, two lines, and `2.35` with CRLF refused as malformed with the D2 message; a leading-zero value `2.035` compared as 35; and a damaged `BUILD_INFO.json` next to a valid `MIN_GLIBC` that does not change the verdict. Verify `python3 tests/install_preflight_test.py` passes and each refusal case asserts that no files changed and that sudo was not called

## 4. Layer export list in every preset (D4)

- [x] 4.1 Apply the layer version script and its `LINK_DEPENDS` unconditionally in `pmon_add_vulkan_layer` (D4); verify `./scripts/build-product.sh` (clang-debug) and `PMON_BUILD_DIR=build/clang-release ./scripts/build-product.sh` succeed, and `python3 scripts/portable/check-glibc-compat.py build/clang-release/vklayer | grep -c layer-surface` prints `0`
- [x] 4.2 Verify the sanitizer presets: configure and build `clang-asan` and `clang-tsan`, and run `ctest --preset clang-asan -L unit` and `ctest --preset clang-tsan -L unit`; if either fails because of the version script, apply the D4 fallback, re-run, and note it in the commit message (verified with `scripts/run-sanitizer-tests.sh clang-tsan` instead of the raw `ctest --preset clang-tsan`, which fails 3 pre-existing fork/signal tests under TSan unrelated to the version script)
- [x] 4.3 Run the host unit suite and the integration suite on clang-debug (`ctest --preset clang-debug -L unit`, `./scripts/run-integration-tests.sh --preset clang-debug`); verify both pass
- [x] 4.4 Update the layer comment in `PresentMon/shared/VulkanLayer/CMakeLists.txt` and the sentence in `docs/COMPILERS.md` that ties the export list to the portable build; verify `grep -n 'layer exports only' docs/COMPILERS.md` no longer limits it to the portable preset

## 5. Remove libdecor (D5)

- [x] 5.1 Drop libdecor from the regenerator default and regenerate `scripts/portable/sysroot.manifest` (or hand-edit per D5); verify `git diff scripts/portable/sysroot.manifest` shows only the top-level line change and the two removed `libdecor-*` lines, and `python3 scripts/portable/sysroot.py key` prints a new key
- [x] 5.2 Remove `libdecor-0.so.0` from the gate's executable allowlist and docstring. In `tests/glibc_gate_test.py`, drop libdecor from the layer-tier loop and from the executable-tier allow test, and add a test that an executable needing `libdecor-0.so.0` fails with the `needed` rule. Verify `python3 tests/glibc_gate_test.py` passes
- [x] 5.3 Remove `libdecor-0-0` from the portable CI job's packages and fix the runtime-library count in its comment; verify `grep -n libdecor ../.github/workflows/linux-build.yml` finds nothing
- [x] 5.4 Delete `build/portable-release`, then configure, build, and run `ctest --preset portable-release -L unit` and `ctest --test-dir build/portable-release -L portable --output-on-failure`; verify the new sysroot is acquired, `python3 scripts/portable/sysroot.py check <new root>` prints `self-contained`, and all tests pass
- [x] 5.5 Update the package count in `docs/COMPILERS.md` to 24 (23 archive packages plus the drm overlay package), and update the unpacked size only if `du -sm` of the new `root/` differs from 97; verify `grep -rn libdecor docs README.md scripts cmake ../.github` finds nothing

## 6. Host-native CI job (D3)

- [x] 6.1 Add the `build-host` job to `.github/workflows/linux-build.yml` exactly as in D3, and update the header comment; verify `python3 -c "import yaml,sys; d=yaml.safe_load(open('../.github/workflows/linux-build.yml')); assert set(d['jobs'])=={'build','build-host'}"` succeeds (install `python3-yaml` or use any YAML parser available), and the `build` job's steps are unchanged apart from the D5 edit (`git diff` review)
- [x] 6.2 Reproduce the host job locally: `cmake --preset clang-release -DCMAKE_CXX_COMPILER=clang++`, build, and `./scripts/run-ci-unit-tests.sh --preset clang-release --junit-dir build/clang-release/ci-junit`; verify it passes and JUnit XML files are written
- [x] 6.3 Update the CI paragraph in `README.md` to describe both jobs; verify it names the `clang-release` host-native job and states that it runs the CI-tagged unit tests without the sysroot

## 7. Drop pkg-config flag-field parsing (D10, separable)

- [x] 7.1 Remove the flag-field parsing from `sysroot.py` per D10 and delete `test_check_flags_pkg_config_flag_paths_outside`; verify `python3 tests/sysroot_acquire_test.py` passes, `grep -nE 'shlex|_pc_flag_paths|PC_PATH_FLAGS|PC_FLAG_FIELDS' scripts/portable/sysroot.py` finds nothing, and `python3 scripts/portable/sysroot.py check <current root>` prints `self-contained`
- [x] 7.2 Verify the flag-path coverage moved rather than disappeared: `python3 tests/host_leakage_test.py` passes, including `test_host_include_directory_fails_naming_the_directory` and `test_forwarded_linker_search_path_outside_roots_fails`

## 8. Final integration

- [x] 8.1 Run every `tests/*_test.py` through `./scripts/run-ci-unit-tests.sh --preset portable-release` and the full portable suite `ctest --preset portable-release`; verify all pass
- [x] 8.2 Run `./scripts/run-integration-tests.sh --preset portable-release`; verify it passes
- [x] 8.3 Run the primary live-validation target (PresentBench2 Wayland and XCB) per the live validation procedure on the portable build; verify both captures pass the procedure's audits
- [x] 8.4 Run `openspec validate portable-build-review-fixes --strict`; verify it reports the change as valid

## Workflow follow-up

- Push and confirm that both CI jobs (`build` and `build-host`) pass on the pull request, and that the portable job's
  sysroot cache misses once and is saved.
- At the next release deploy, confirm that the tarball contains `MIN_GLIBC` with `2.35` and that `install.sh` on a
  glibc 2.35+ host proceeds.
- Archive the change once review is complete.
