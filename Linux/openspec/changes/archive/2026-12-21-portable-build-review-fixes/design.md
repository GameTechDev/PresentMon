# Design

## Context

Follow-up to the archived `add-portable-glibc-build` change and review rounds 1 to 4 (`harden-portable-gates*`). See
proposal.md for the Why. Facts that shape the approach:

- `cmake/PmonPortableToolchain.cmake` is read both by the top-level configure and by every compiler-probe
  `try_compile` scratch project. Scratch projects cannot see the parent's CMake cache. The file already passes the
  resolved compiler to them through `ENV{CXX}`, because `set(ENV{...})` in the configuring CMake process is visible to
  its in-process scratch configures.
- `scripts/portable/sysroot.py path|ensure` resolves the cache directory as `--cache-dir`, then
  `PMON_SYSROOT_CACHE_DIR`, then `${XDG_CACHE_HOME:-~/.cache}/presentmon-linux/sysroot`, and prints
  `<cache>/<key>/root`.
- `CMAKE_CXX_FLAGS` is seeded once from `CMAKE_CXX_FLAGS_INIT`, so its `--gcc-install-dir` keeps the first sysroot
  path. The top-level portable block fails configure ("delete this build tree") when the implicit include directories
  do not match the current sysroot. A changed sysroot path therefore always means a new build tree; this change does
  not alter that rule.
- `install.sh` already uses `python3` (optionally, with a fallback) to read `fullVersion`. The JSON preflight parser
  exists only to avoid python for `minGlibc`.
- Nothing in the product or its CMake uses libdecor. Built `presentbench2` has no libdecor `DT_NEEDED`.
- The code needs libstdc++ 14 or newer. Before this branch, CI built `clang-release` on `ubuntu-24.04`, whose
  libstdc++ 14 is sufficient.

## Goals / Non-Goals

**Goals:**
- Every item in proposal.md, with each contract fixed here so the implementer makes no design choices.
- Net reduction in shipped script code and test volume.

**Non-Goals:**
- Garbage collection of old sysroot cache entries.
- Moving an existing build tree to another sysroot cache without deleting the tree (a changed sysroot path still needs
  a fresh tree, see Context).
- Any change to the gate's ELF rules other than the libdecor allowlist entry.
- Running the portable-only checks, shader checks, or include-boundary checks in the host-native CI job.
- Changing how `install.sh` reads `fullVersion`.

## Component Organization

| Component | Kind | New/Modified | Location | Responsibility after this change |
|---|---|---|---|---|
| Portable toolchain | CMake toolchain file | Modified | `cmake/` | Resolves compiler, lld, python3, and the sysroot; records the cache directory in the tree's cache (D1) |
| Top-level portable block | CMake | Modified | top-level `CMakeLists.txt` | Adds the acquisition tool to the configure dependencies (D6) |
| Layer build | CMake | Modified | `PresentMon/shared/VulkanLayer/` | Applies `layer-exports.map` in every preset (D4) |
| Sysroot acquisition tool | script | Modified | `scripts/portable/sysroot.py` | Drops pkg-config flag-field parsing (D10); remains owner of `GCC_RELEASE_DIR` |
| Manifest and regenerator | data and script | Modified | `scripts/portable/` | No libdecor (D5) |
| Compatibility gate | script | Modified | `scripts/portable/check-glibc-compat.py` | No libdecor in the executable allowlist (D5) |
| Host-leakage check | script | Modified | `scripts/portable/check-host-leakage.py` | Uses `GCC_RELEASE_DIR` from the acquisition tool (D9) |
| Deploy | script | Modified | `scripts/deploy-presentmon.sh` | Uses the tree's recorded cache directory (D1); writes `MIN_GLIBC` (D2) |
| Installer | shipped script | Modified | `scripts/package/install.sh` | Preflight reads `MIN_GLIBC` (D2) |
| CI unit-test runner | script | Modified | `scripts/run-ci-unit-tests.sh` | Discovers `tests/*_test.py` (D8) |
| CI workflow | GitHub Actions | Modified | `.github/workflows/linux-build.yml` | New host-native job (D3); libdecor removed from the portable job (D5) |
| Script tests | test harness | Modified | `tests/` | Follow the behavior changes above |
| Docs | document set | Modified | `docs/COMPILERS.md`, `README.md` | Cache pinning, package count, host CI job |

Dependency direction is unchanged. `check-host-leakage.py` gains an import of `sysroot.py`, a sibling module in the
same directory; `check-glibc-compat.py` already imports `sysroot_manifest.py` the same way. `install.sh` depends only
on the files shipped next to it. No product C++ source changes.

**Left to the plan:** exact placement of edited blocks within each file, helper-function boundaries in shell and
Python, and test method names.

## Decisions

### D1. Build-tree-pinned sysroot cache directory

Contract: the CMake cache variable `PMON_SYSROOT_CACHE_DIR` (type `PATH`) in a portable build tree holds the absolute
sysroot cache directory that tree uses.

Toolchain behavior, in the sysroot step:
1. If the cache variable is defined and non-empty (`$CACHE{PMON_SYSROOT_CACHE_DIR}`), pass
   `--cache-dir <that value>` to both `sysroot.py path` and `sysroot.py ensure`. If the environment variable
   `PMON_SYSROOT_CACHE_DIR` is also non-empty, and its `file(REAL_PATH)` differs from the cache value's
   `file(REAL_PATH)`, emit `message(WARNING)` with exactly: `PMON_SYSROOT_CACHE_DIR in the environment (<env>)
   differs from this build tree's recorded sysroot cache (<cached>); using the recorded one. To use another cache,
   delete this build tree and configure again with the new PMON_SYSROOT_CACHE_DIR.`
2. Otherwise, pass no `--cache-dir` (the tool applies environment or default as today).
3. After the sysroot path is obtained, derive the cache directory as the parent of the parent of the printed `root`
   path. Always set the cache variable to that value with `CACHE PATH "<docstring>" FORCE`, so that an explicit untyped
   `-DPMON_SYSROOT_CACHE_DIR=<dir>` (an `UNINITIALIZED` entry) is recorded as `PATH` too and the deploy accepts it; the
   derived directory equals the recorded or supplied one, so a reconfigure does not change it.
   Docstring: `Sysroot cache directory of this portable build tree (recorded on first configure)`.
4. Always `set(ENV{PMON_SYSROOT_CACHE_DIR} <derived dir>)`, so the in-process `try_compile` scratch projects (which
   take branch 2) resolve the same directory.

An explicit `-DPMON_SYSROOT_CACHE_DIR=<dir>` therefore wins over the environment. On an existing tree it changes the
sysroot path, and the existing implicit-include check then asks for a fresh tree. This is intended (Non-Goals).
Existing trees without the variable record it on their next configure (spec: "Existing tree without a recorded
directory").

Deploy behavior: after the existing portable-configuration checks, read the value of the line
`PMON_SYSROOT_CACHE_DIR:PATH=<dir>` from `CMakeCache.txt`. When it is absent or empty, that is a fifth
`portable_problem` with exactly the text `PMON_SYSROOT_CACHE_DIR is not recorded`, checked after the existing four, in
the same failure path. For the runtime check, replace `sysroot.py ensure` with
`sysroot.py path --cache-dir "<dir>"`. Deploy never acquires; a failure keeps the existing
`deploy_fail_staged "sysroot setup failed"` path.

Rejected: persisting `CMAKE_SYSROOT` itself. The key already determines the entry, and recording the directory lets a
manifest bump resolve the new key in the same cache. Rejected: writing the directory to a file in the build tree. The
CMake cache is where deploy already reads tree facts.

### D2. `MIN_GLIBC` replaces JSON parsing in the installer

File contract: `MIN_GLIBC` at the package root, mode 0644, content `<MAJOR>.<MINOR>\n` (ASCII, one line).

Deploy writes it from the same `min_glibc` value it already passes to `BUILD_INFO.json`
(`sysroot.py info glibc-baseline`). It is written before `manifest.txt` and `SHA256SUMS` are generated, so both list
it. `BUILD_INFO.json` keeps `minGlibc` unchanged.

Installer preflight, replacing `json_structure_ok`, `top_level_values`, and the body of `check_glibc`. It still runs
before any prompt or filesystem change. Order and exact stderr messages:
1. Neither exists nor is a symlink: `install: WARNING: no MIN_GLIBC in this package; skipping the glibc check`, then
   continue.
2. Not a regular readable file (a directory, a dangling symlink, or unreadable), or reading it fails:
   `install: MIN_GLIBC cannot be read; refusing to install (damaged package)`, exit 1.
3. The value is the whole file content read by command substitution (trailing newlines stripped, nothing else
   trimmed). If it does not match `^[0-9]+\.[0-9]+$`:
   `install: MIN_GLIBC records a malformed glibc version '<value>' (expected MAJOR.MINOR); refusing to install`,
   exit 1.
4. The host-version logic and its messages are unchanged (`getconf GNU_LIBC_VERSION`, the "glibc-based Linux
   distribution is required" refusal, and `this package requires glibc <b> or newer; this host has glibc <h>`).
   Numeric comparisons use base-10 arithmetic (`10#`) so leading zeros are never read as octal.

No python, awk, or sed is used by the preflight. `BUILD_INFO.json` is not read by the preflight.

Rejected: substituting the value into the staged `install.sh`. That gives two copies of the installer (repository and
staged) that behave differently, and it makes the installer's own tests depend on the deploy.

### D3. Host-native CI job

Add a second job with id `build-host` to `linux-build.yml`. Do not rename or restructure the existing `build` job,
because branch protection may reference its check name. The new job runs in parallel (no `needs`), on
`ubuntu-24.04`, under the workflow's existing `defaults` and `permissions`. Steps:
1. Checkout (`actions/checkout@v4`).
2. Install: the same `llvm.sh 21` bootstrap as the portable job, then `apt-get install -y --no-install-recommends`
   `cmake ninja-build glslang-tools pkg-config python3 libwayland-bin libstdc++-14-dev libvulkan-dev libwayland-dev
   wayland-protocols libxcb1-dev`.
3. Configure: `cmake --preset clang-release -DCMAKE_CXX_COMPILER=clang++-21`.
4. Build: `cmake --build --preset clang-release -j "$(nproc)"`.
5. Unit tests: `./scripts/run-ci-unit-tests.sh --preset clang-release --junit-dir build/clang-release/ci-junit`
   (step id `ci_unit_tests`).
6. JUnit publishing and artifact upload, mirroring the portable job's two steps and conditions, with report name
   `CI unit tests (Catch [ci], host-native)`, path `Linux/build/clang-release/ci-junit/*.xml`, and artifact name
   `ci-unit-test-junit-host-${{ github.run_id }}`.

The job sets no `PMON_SYSROOT_CACHE_DIR` and has no cache steps. The script tests run in both jobs; this duplication
(about 30 s) is accepted, so that the runner stays uniform. Update the workflow's header comment to name both jobs.

### D4. Layer export list in every preset

In `pmon_add_vulkan_layer`, the `--version-script` link option and the `LINK_DEPENDS` property move out of the
`if(PMON_PORTABLE)` block and apply unconditionally. The comment says the layer exports only the Vulkan loader entry
points in every preset. Pre-decided fallback: if `clang-asan` or `clang-tsan` fails to link the layer, or fails its
unit or integration tests because of the version script, wrap only those two statements in
`if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=")`, and record that in the task's completion note. No other condition
is allowed.

### D5. Remove libdecor

- `regenerate-sysroot-manifest.sh`: drop `libdecor-0-0 libdecor-0-dev` from the default `top_level`.
- `sysroot.manifest`: regenerate at the unchanged default snapshot. The expected diff is exactly: the `# top-level:`
  line without those two names, and the two `libdecor-*` package lines removed. If regeneration cannot run (no network
  or no apt), make exactly that edit by hand. If regeneration produces any other difference, stop and escalate.
- `check-glibc-compat.py`: `EXECUTABLE_NEEDED_ALLOWLIST` loses `libdecor-0.so.0`; the module docstring tier text
  follows.
- `linux-build.yml` portable job: drop `libdecor-0-0`; the comment's "four runtime libraries" becomes "three".
- `docs/COMPILERS.md`: "26 packages: 25 archive packages plus the drm overlay package" becomes "24 packages: 23 archive
  packages plus the drm overlay package". Keep "about 22 MiB". Update "about 97 MB" only if `du -sm` of the new
  `root/` differs from 97.
- The new manifest changes the sysroot key. Every cache, including CI's, misses once, and existing portable trees need
  deletion (D6 makes them reconfigure, and the implicit-include check then asks for a fresh tree).

### D6. Reconfigure on acquisition-tool change

In the top-level `PMON_PORTABLE` block, also append `${CMAKE_SOURCE_DIR}/scripts/portable/sysroot.py` to
`CMAKE_CONFIGURE_DEPENDS`, next to the manifest. No other files are added: `sysroot_manifest.py` does not feed the key.

### D7. python3 only

`find_program(_pmon_python3 NAMES python3)` in the toolchain. The existing fatal message is unchanged.

### D8. Script tests discovered by pattern

`run-ci-unit-tests.sh` replaces the literal list with a `nullglob` loop over `"${repo_root}"/tests/*_test.py`, taking
each file's basename for the log line and the summary row. If the glob matches nothing, it prints
`run-ci-unit-tests.sh: no tests/*_test.py script tests found` to stderr and exits 1 before running anything. The
glob's order (bash's sorted expansion) is accepted. Today it matches exactly the eight files in the old list.

### D9. GCC installation directory from one constant

`check-host-leakage.py` imports `GCC_RELEASE_DIR` from the sibling `sysroot.py`. `find_gcc_dir` returns
`os.path.join(sysroot_root, GCC_RELEASE_DIR)`, and it exits through the existing `SystemExit` message path when that
is not a directory. The `GCC_RELEASE_GLOB` constant and `glob` import are removed if unused. Because the script's
directory is `sys.path[0]` when it runs as a script, the import works under ctest. `tests/host_leakage_test.py`
inserts the portable scripts directory into `sys.path` before loading the module, the same way
`tests/glibc_gate_test.py` does. The toolchain keeps its literal `15`, since CMake cannot import the constant. The
existing acceptance step in `sysroot.py` already fails when that directory lacks the link inputs.

### D10. Drop pkg-config flag-field parsing (separable)

In `sysroot.py`, remove `PC_FLAG_FIELDS`, `PC_PATH_FLAGS`, `_pc_flag_paths`, the `Cflags`/`Libs` branch of
`_pc_violations`, and the `shlex` import. The variable-assignment rules (absolute value, expansion escaping the root)
stay. The docstring says flag fields are judged by the host-leakage check. Remove
`test_check_flags_pkg_config_flag_paths_outside`. The host-leakage check already covers flag paths in the build
through `test_host_include_directory_fails_naming_the_directory` and
`test_forwarded_linker_search_path_outside_roots_fails`.

If the developer drops this item, also remove the `## REMOVED Requirements` and `## ADDED Requirements` sections
from `specs/toolchain/portable-sysroot/spec.md` of this change, so the main spec's `Sysroot is self-contained` stays
as it is. Then delete group 7 from tasks.md and its line from the proposal.

## Sequencing

1. Small CMake and script fixes (D6, D7, D8, D9): independent, low risk, no behavior change for users.
2. Cache-directory pinning (D1): toolchain and deploy together, because deploy reads the cache variable the toolchain
   writes.
3. `MIN_GLIBC` (D2): deploy and installer together, so a package is never produced that the installer cannot read.
4. Layer export list everywhere (D4): it needs host and sanitizer builds to verify, so it comes after the script-only
   groups.
5. libdecor removal (D5): it changes the sysroot key, so it comes after the groups verified against the current
   sysroot and needs a fresh portable tree.
6. Host-native CI job (D3): it comes after D4 and D5, so its first run already reflects the final layer and workflow.
7. pkg-config trim (D10): last and separable.
8. Docs and final verification.

## Risks / Trade-offs

- [The host job fails because the runner's libstdc++ 14 lacks a feature the code now uses] -> Do not change product
  source in this change. Escalate with the failing diagnostic.
- [The version script breaks a sanitizer preset] -> Use the pre-decided fallback in D4.
- [A developer relies on changing `PMON_SYSROOT_CACHE_DIR` in the environment to redirect an existing tree] -> The
  warning in D1 names the remedy. Redirecting already required a fresh tree.
- [Older packages have `BUILD_INFO.json` with `minGlibc` but no `MIN_GLIBC`] -> Each package ships its own
  `install.sh`, so an old package keeps its old preflight. Only a new `install.sh` copied into an old package would
  skip the check, which is not a supported flow.
- [Removing flag-field parsing lets a bad `.pc` into a published sysroot] -> It is caught at test time by the
  host-leakage check if any target uses it, and the manifest is pinned and maintainer-regenerated.

## Migration Plan

- Developers: delete `build/portable-release` after pulling the libdecor group (new sysroot key). The first configure
  downloads the new sysroot once.
- CI: the sysroot cache misses once. No workflow input changes.
- Rollback: revert the commits. A reverted manifest selects the old key, whose cache entry may still exist.
