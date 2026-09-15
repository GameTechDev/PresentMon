# Build toolchain (Clang)

PresentMon-Linux is **Clang-only** (`clang++`). CMake presets select the build type and output directory; you do not need to set the compiler elsewhere.

## Presets

| Preset | Build type |
|--------|------------|
| `clang-debug` | Debug |
| `clang-release` | Release |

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
