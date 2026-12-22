# PresentMon-Linux

Command-line tool for monitoring 3D application and graphics hardware performance on Linux, inspired by [PresentMon](https://github.com/GameTechDev/PresentMon) on Windows with a narrower scope.

Captures **Vulkan present API intervals** and session **FPS** (presents per session wall time) via a loader layer and reports a summary to stdout. Capture artifacts use the target process name as **`--outname`** unless you override it (see [Run capture](#run-capture)).

## Build

Run these commands and the examples below from the `Linux/` directory.

```bash
cmake --preset clang-debug
cmake --build --preset clang-debug
ctest --preset clang-debug -L unit
./build/clang-debug/presentmon -- /path/to/vulkan/app --args
# optional timed stop:
./build/clang-debug/presentmon --duration 10 -- /path/to/vulkan/app --args
```

See [docs/COMPILERS.md](docs/COMPILERS.md).

## Deploy (release tarball)

From `Linux/`, cut a **release** package. The deploy builds the `portable-release` preset (glibc 2.35 baseline, static C++ runtime, pinned sysroot; see [docs/COMPILERS.md](docs/COMPILERS.md)), then runs the glibc compatibility gate (`scripts/portable/check-glibc-compat.py`) and the old-glibc runtime check (`scripts/portable/run-old-glibc-runtime-test.py`) on the staged files. A failed check stops the deploy before anything is packed. Output goes under `dist/`:

```bash
./scripts/deploy-presentmon.sh --beta-release   # example: auto beta.N+1
```

Operator docs in the tarball: [docs/QUICKSTART.md](docs/QUICKSTART.md), [docs/USER_GUIDE.md](docs/USER_GUIDE.md). Base semver lives in [`VERSION`](VERSION); beta suffixes are applied at deploy time.

Target architecture for measurement, metrics, and export: [docs/MEASUREMENT_AND_METRICS_ARCHITECTURE.md](docs/MEASUREMENT_AND_METRICS_ARCHITECTURE.md).

During capture, optional polled system/GPU metrics are sampled on a ~100 ms cadence (Intel-first hardware scope today). Setup and column availability are in [Telemetry prerequisites](#telemetry-prerequisites).

## Requirements

- CMake 3.20+
- Ninja
- Clang (`clang++`) with C++23
- [Vulkan SDK](https://vulkan.lunarg.com/) or system Vulkan headers + loader (for `pmon_vulkan_layer`)
- Git (FetchContent downloads dependencies at configure time)

## Run capture

Spawn a child with the layer enabled. By default the Vulkan layer lives in **`vklayer/`** next to the **`presentmon`** executable (`vklayer/libpmon_vulkan_layer.so` and `vklayer/VkLayer_PresentMon.json`). Override with **`--framework-path`** if needed.

By default the monitor runs until the child process exits. Use **`--duration`** to stop the child after a timeout (SIGTERM). On single-segment captures (default and timed modes, not hotkey/signal toggle), PresentMon also sends SIGTERM to the **presenting process** reported by the Vulkan layer when the session ends; use **`--no-autokill`** to leave that process running after `presentmon` exits.

**Capture timing** (pick one family; they are mutually exclusive):

| Mode | Flags | Behavior |
|------|-------|----------|
| Until child exit | (default) | Record from spawn until the child exits |
| Timed | `--duration`, `--stop`, optional `--delay` | Warmup discard, then record for a fixed window; timed end sends SIGTERM to the child |
| Hotkey toggle | `--capture-hotkey` [combo] | Idle until first chord; each start/stop writes `<outname>_NNN_*` outputs; child keeps running |
| Signal toggle | `--capture-signals` | Same as hotkey, but toggle with **SIGUSR1** (`kill -USR1 <presentmon_pid>`) |

Hotkey default chord is **ctrl+shift+c**. Custom combos use **`MOD+MOD+KEY`** (e.g. `ctrl+shift+f12`). Global hotkeys read the seat keyboard through evdev (`/dev/input/event*`), not X11/Wayland focus—add your user to the **`input`** group (`sudo ./scripts/install-input-group-permissions.sh`, then log out and back in or **`newgrp input`**). Use **`--capture-signals`** if hotkeys cannot grab input.

Toggle segments number outputs **`_001`**, **`_002`**, … before `_frames.csv` / `_summary.txt`. Single-segment (default/timed) runs keep the original names without `_001`.

### Steam daemon mode (`--steam`)

Quit the Steam client if one is already running (or let **`presentmon --steam`** fail and shut Steam down before retrying). Start capture and Steam together (no `--` child):

```bash
presentmon --steam --summary --outname ./steam-session
```

PresentMon refuses to start if a **`steam`** client is already running (error in log). It launches **`steam`** with the same Vulkan layer environment as spawn mode (`VK_LAYER_PATH`, `VK_INSTANCE_LAYERS`, `PMON_IPC_SOCKET`, …). Launch **native and Proton** titles from the Steam UI or with **`steam -applaunch <AppId>`** in another terminal—Steam sets Proton/sniper/compat for the game; **no extra `STEAM_COMPAT_*` or `SteamAppId` exports on the `presentmon` command line**. Each title is locked on the **first qualifying present**, then captured using the same timing/toggle flags as spawn mode (**`--delay` / `--stop` / `--duration`** anchor at lock-on). When a game exits, outputs are written under the **`--outname`** directory; PresentMon waits for the next title.

**Signals** (send to the **`presentmon`** pid):

| Signal | Scope | Effect |
|--------|-------|--------|
| **SIGINT** (Ctrl+C) | Steam daemon | Stop Steam and exit **`presentmon`** |
| **SIGUSR1** | Toggle capture (`--capture-signals`) | Start/stop recording segments |
| **SIGHUP** | Steam daemon only | End the **active game** (wrap in-progress capture, SIGTERM presenter); daemon stays up for the next title. Ignored with a log warning in spawn mode or when no game is locked on. **`--no-autokill` does not block SIGHUP.** |

**Ctrl+C** in spawn mode stops **`presentmon`** and the spawned child as usual.

The default layer directory is **`<presentmon-exe-dir>/vklayer`** (only the layer **`.so`** and manifest—no extra build artifacts).

Run from a logged-in graphical session (`DISPLAY` or `WAYLAND_DISPLAY` set). Relative **`--framework-path`** values are resolved to absolute paths before the child starts so a child **`chdir`** does not break layer loading. When `./GravityMark/bin/GravityMark.x64` is the child, the monitor sets the working directory to `GravityMark/bin` automatically (override with **`--child-cwd`**).

Do not use **`steam -applaunch <AppId>`** as the **`--` child** when the Steam client is already running on the seat—it often exits immediately with no presents. Use **`--steam`** and applaunch separately instead.

### Example: standalone Vulkan (GravityMark)

Unpack the benchmark to `./GravityMark` (see [Tests](#tests)).

```bash
./build/clang-debug/presentmon --duration 30 --summary --outname ./gravitymark-example -- ./GravityMark/bin/GravityMark.x64 -vk -width 640 -height 360 -fullscreen 0 -vsync 0 -benchmark 1 -close 1 -count 1 -asteroids 1000
```

### Example: Steam native Linux Vulkan (Counter-Strike 2, AppId 730)

Start the daemon, then launch CS2 from Steam (UI or applaunch). Timers anchor at **first present** after lock-on.

```bash
./build/clang-debug/presentmon --steam --stop 45 --delay 15 --summary --outname ./cs2-example &
PMON_PID=$!
# When the log shows the daemon waiting for a presenter:
steam -applaunch 730
# After capture finishes (or kill -INT $PMON_PID to stop Steam and exit presentmon)
```

### Example: Steam Proton DXVK (Frostpunk, AppId 323190)

Same pattern—Proton prefix and libraries are handled by Steam when you applaunch.

```bash
./build/clang-debug/presentmon --steam --stop 120 --delay 60 --summary --outname ./frostpunk-example &
PMON_PID=$!
steam -applaunch 323190
```

Manual **`steam-launch-wrapper`** / **`reaper`** spawn chains after **`--`** are for debugging only; routine captures should use **`--steam`**.

**Output files** (prefix = target executable basename without extension, or **`--outname`** if set; directory is cwd unless `--outname` includes a path):

- Every capture writes `<prefix>_frames.csv`.
- **`--summary`**: also `<prefix>_summary.txt`.
- Override prefix with **`--outname ~/Desktop/my-run`**.

**`--overlay`** (preview) also draws a translucent frametime / GPU / CPU utilization and temperature panel inside the Vulkan target; see [USER_GUIDE.md](docs/USER_GUIDE.md#performance-overlay---overlay--preview).

## Telemetry prerequisites

Most frame CSV telemetry columns use normal user-readable `/proc` and `/sys`. The following need extra setup or matching hardware:

- **`cpu_power`** — Intel RAPL (`energy_uj`). Run once: `sudo ./scripts/install-powercap-rapl-permissions.sh` (makes the counter readable; adds you to group `powercap`). If `getent group powercap` lists you but `groups` does not, run `newgrp powercap` or reboot, then verify: `test -r /sys/class/powercap/intel-rapl/intel-rapl:0/energy_uj`.
- **`gpu_load`, `gpu_vram_used`, `vram_used_bytes`** — Intel `i915`/`xe` POC via the capture child’s `/proc/<pid>/fdinfo` (not AMD/NVIDIA). Allow a few seconds after start for fd discovery and non-zero load.
- **`gpu_temp`, `gpu_power`, `gpu_core_clock`** — Intel GPU sysfs/hwmon (same POC scope).
- **`gpu_mem_clock`** (**VRAMFrequency** in frame CSV) — Usually empty on Intel Arc; no separate setup fixes it today.

**Work in progress:** GPU telemetry still varies by distro, driver, and GPU. These frame CSV columns are often missing or unhelpful depending on environment: **GPUTemperature**, **GPUFrequency**, and **GPUUtilization** (column present but values often all zero).

If RAPL is present but unreadable, the capture summary line `cpu_power_w: unavailable …` indicates the steps above.

## Tests

- **CI (GitHub Actions):** On push or pull request targeting branch **`pmon-linux`** (when `Linux/**` changes), workflow [Linux build](../.github/workflows/linux-build.yml) runs two jobs in parallel. The `build` job builds the **`portable-release`** preset with Clang 21 and lld 21 from apt.llvm.org, caches the pinned sysroot under its sysroot key (`python3 scripts/portable/sysroot.py key`, derived from the manifest `scripts/portable/sysroot.manifest` and the sysroot format version) saved as soon as configure acquires it, and runs CI-tagged unit tests (`./scripts/run-ci-unit-tests.sh`, Catch tag `[ci]`), the generated-shader and include-boundary checks, the glibc compatibility gate, the old-glibc runtime test, and the host-leakage check (`scripts/portable/check-host-leakage.py`). The `build-host` job builds the host-native **`clang-release`** preset against the runner's own packages, without the sysroot, and runs only the CI-tagged unit tests (`./scripts/run-ci-unit-tests.sh --preset clang-release`). Full local unit suite is broader than CI.
- **Unit:** `ctest --preset clang-debug -L unit` (or run `presentmon_linux_unit_tests`)
- **Integration (GravityMark / vkcube):** unpack presenter to `./GravityMark` (or set `GRAVITYMARK_DIR`), install **vulkan-tools** for optional vkcube smoke via `scripts/run-vkcube-presenter.sh`, then `./scripts/run-integration-tests.sh` (defaults to `build/clang-debug`; or `--preset clang-debug` / `--build-dir build/clang-debug`). The script attaches the logged-in user's Wayland/X11 session when `DISPLAY`/`WAYLAND_DISPLAY` are unset (e.g. SSH). You can still `source ./scripts/graphical-session-env.sh` manually before other commands.

The capture CLI binary is **`presentmon`** (`build/<preset>/presentmon`). CMake test executables are named **`presentmon_linux_unit_tests`** / **`presentmon_linux_integration_tests`**.

## License

PresentMon Linux is distributed under the [MIT license](../LICENSE.txt).
See [third-party notices](../THIRD_PARTY.txt) for dependency and attribution details.
