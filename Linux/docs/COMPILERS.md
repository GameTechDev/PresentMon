# Build toolchain (Clang)

PresentMon-Linux is **Clang-only** (`clang++`). CMake presets select the build type and output directory; you do not need to set the compiler elsewhere.

## Presets

| Preset | Build type |
|--------|------------|
| `clang-debug` | Debug |
| `clang-release` | Release |
| `portable-release` | Release, built against the pinned glibc 2.35 sysroot (see [Portable release build](#portable-release-build)) |

Configure, build, and test:

```bash
cmake --preset clang-debug
cmake --build --preset clang-debug
ctest --preset clang-debug
```

Binary directory: `build/<preset-name>/` (for example `build/clang-debug/presentmon`).

Do **not** run `cmake -S . -B build` or configure directly into `build/`. CMake will refuse that path so preset trees (`build/clang-debug/`, etc.) stay the single supported layout.

Equivalent manual configure (same as `clang-debug`):

```bash
cmake -S . -B build/clang-debug -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++
```

## Portable release build

Purpose: the `portable-release` preset builds release binaries and the Vulkan layer against a pinned Ubuntu 22.04 sysroot (glibc 2.35, GCC 15.2 libstdc++ headers), so the output runs on distributions with glibc 2.35 or newer. The C++ runtime is linked statically. Every preset, portable and host, links the Vulkan layer with the same export list (`PresentMon/shared/VulkanLayer/layer-exports.map`), so the layer exports only its Vulkan loader entry points everywhere. The host presets (`clang-debug`, `clang-release`, `clang-asan`, `clang-tsan`) never use the sysroot.

```bash
cmake --preset portable-release
cmake --build --preset portable-release
ctest --preset portable-release -L unit
```

Use `./scripts/run-ci-unit-tests.sh --preset portable-release` and `./scripts/run-integration-tests.sh --preset portable-release` for the same suites the CI workflow runs.

**First configure download.** The first `cmake --preset portable-release` downloads about 22 MiB (24 packages: 23 archive packages plus the drm overlay package, measured at the pinned snapshot) from the Ubuntu archive snapshot and the Ubuntu toolchain PPA snapshot, verifies every package against its pinned SHA-256 digest, and unpacks them into a self-contained sysroot of about 97 MB. Later configures reuse the cached sysroot without network access. The package list is `scripts/portable/sysroot.manifest`. Changing the manifest, or the acquisition format version in `scripts/portable/sysroot.py`, selects a new cache entry and downloads a new sysroot. After a manifest change, delete `build/portable-release` before reconfiguring so the tree picks up the new sysroot.

**Cache location.** `${XDG_CACHE_HOME:-~/.cache}/presentmon-linux/sysroot/<key>/root`, where `<key>` is printed by `python3 scripts/portable/sysroot.py key` (the manifest digest combined with the acquisition format version). Set `PMON_SYSROOT_CACHE_DIR` to another directory to move the cache, for example `PMON_SYSROOT_CACHE_DIR=/var/tmp/pmon-sysroot cmake --preset portable-release`. Host presets never read or create this cache.

A portable build tree records its cache directory in its CMake cache (`PMON_SYSROOT_CACHE_DIR`) on its first configure, and every later configure uses that recorded directory, including the automatic reconfigure a build starts from a shell without the variable. A different `PMON_SYSROOT_CACHE_DIR` in the environment is ignored with a warning. To move a tree to another cache, delete the tree and configure again with the new value. A tree configured before the variable was recorded records its directory on its next configure.

**Required host tools.**

- `clang++` 21 or newer. The preset uses `clang++`. Where Clang 21 is installed only under a versioned name (as on the CI runner), pass `-DCMAKE_CXX_COMPILER=clang++-21` and pass the same option on every later configure of that tree: a configure with a different compiler, including a bare `cmake --preset portable-release`, makes CMake discard the cache and reconfigure without the portable toolchain. The sysroot cache directory follows the same rule: a tree keeps the directory it recorded on first configure (see Cache location). `scripts/deploy-presentmon.sh` configures with the preset's `clang++` (set `PMON_DEPLOY_CXX=clang++-21` to select a versioned compiler; it is passed as `-DCMAKE_CXX_COMPILER` on every deploy) and stops before building when `build/portable-release` is not a portable configuration; delete the tree and deploy again. Deploy always enables `BUILD_TESTING` and `PMON_BUILD_PRESENTBENCH2`. Configure fails on an older clang.
- `lld`: `ld.lld` or `ld.lld-21`, next to the compiler or on `PATH`. Configure fails when it is missing.
- `python3`, used to acquire and check the sysroot. No `curl` is needed.
- `dpkg-deb`, or `ar` and `tar` (plus `zstd` or `xz` when the package archive needs them).
- The same host build tools as the other presets: `cmake`, `ninja`, `pkg-config`, and `wayland-scanner`.

**Sanitizers are host-only.** `clang-asan` and `clang-tsan` build against host libraries and are not available in the portable build.
