# presentmon user guide

Command-line monitor for Vulkan application performance on Linux. It captures **present API intervals** and session **FPS**, and can write **CSV** and **summary** files.

## Requirements

- Linux with a **Vulkan loader** and drivers for your GPU
- A **logged-in graphical session** (`DISPLAY` or `WAYLAND_DISPLAY` set)
- For optional **CPU package power** (`cpu_power` in CSV): Intel RAPL sysfs and the telemetry setup in [Telemetry](#telemetry) (bundled with this package under `extras/telemetry/`)
- For **`--capture-hotkey`**: read access to keyboard evdev devices (`/dev/input/event*`). Add your user to the **`input`** group—bundled script **`extras/hotkey/install-input-group-permissions.sh`** (or enable hotkey setup when running **`install.sh`**)—then **log out and back in** or run **`newgrp input`**. If hotkeys cannot grab input, use **`--capture-signals`** (**SIGUSR1** to the **presentmon** pid) instead.

GPU telemetry columns today target **Intel** GPUs (`i915` / `xe`) where noted below.

## Installation layout

**Portable (default):** extract the tarball and run from that directory. The folder name includes your release version (for example `presentmon-0.1.0-beta.1/`).

**System install (optional):** one install at a time under **`/opt/presentmon/`**. Installing again **replaces** the previous copy (no side-by-side versions).

```text
# Portable extract tree (example)
presentmon-0.1.0-beta.1/
  presentmon
  vklayer/
    libpmon_vulkan_layer.so
    VkLayer_PresentMon.json
  install.sh
  uninstall.sh
  USER_GUIDE.md
  QUICKSTART.md

# After ./install.sh → /opt (same layout under /opt/presentmon/)
/opt/presentmon/
  presentmon
  vklayer/
  install.sh
  uninstall.sh
  .installed-version    # full version string of this install
  ...
```

By default the layer path is **`<presentmon-exe-dir>/vklayer`**. Override with **`--layer-path`** if needed.

### Compatibility with other Vulkan layers

For the time being, use the PresentMon capture layer separately from other
explicit Vulkan layers, including `VK_LAYER_KHRONOS_validation`. PresentMon
configures Vulkan layer discovery for the process it launches; combining that
environment with another explicit layer can make the other layer undiscoverable
or otherwise interfere with layer loading. Do not treat simultaneous use as a
supported validation configuration.

This interaction needs further investigation. In particular, PresentMon should
be evaluated for layer discovery, environment composition, ordering, and
chaining with validation, overlay, capture, and vendor layers. Potential
ameliorations may include composing rather than replacing layer search paths
and explicitly controlling compatible layer ordering.

Until that work is complete, this limitation may prevent PresentMon from being
used in production scenarios that require another Vulkan layer. It also limits
R&D and validation workflows that need PresentMon capture and Vulkan validation
or instrumentation in the same process. Validate those paths separately and
record that simultaneous layer interoperability was not tested.

Run **`./install.sh`** to install to **`/opt/presentmon/`** (replaces any prior install) or stay **portable** and run **`./presentmon`** from the extract directory. The installer can optionally add **presentmon** to your **PATH** via a symlink at **`/usr/local/bin/presentmon`** (default: no), and optionally run telemetry permissions setup.

### Uninstall (/opt install only)

From the installed tree:

```bash
sudo /opt/presentmon/uninstall.sh
```

Or non-interactive: **`sudo /opt/presentmon/uninstall.sh --yes`**

This removes **`/opt/presentmon/`** and **`/usr/local/bin/presentmon`** when that symlink points at this install. It does **not** remove Intel RAPL udev rules or **`powercap`** group membership.

After uninstall, you can still use a portable copy from an extracted tarball.

## Basic capture (spawn mode)

```bash
./presentmon --summary --outname ./capture -- /path/to/app --args
```

- **`--`** separates **presentmon** flags from the **child command**.
- Default: record until the child exits.
- **`--duration N`**: stop after N seconds of recording (SIGTERM to child).
- **`--stop N`** / **`--delay N`**: timed window anchored at child start (see **`presentmon --help`**).
- **`--keep-first-frame`**: retain each swap chain's first frame in the CSV with `NA` for `msBetweenPresents`.

On single-segment runs, **presentmon** may SIGTERM the **presenting process** when capture ends unless you pass **`--no-autokill`**.

## Capture timing modes

| Mode | Flags | Behavior |
|------|-------|----------|
| Until child exit | (default) | Record from spawn until the child exits |
| Timed | `--duration`, `--stop`, optional `--delay` | Warmup discard, then fixed window; timed end SIGTERM to child |
| Hotkey toggle | `--capture-hotkey` [combo] | Toggle segments; child keeps running |
| Signal toggle | `--capture-signals` | Toggle with **SIGUSR1** to the **presentmon** pid |

Hotkey default: **ctrl+shift+c**. Custom combos: **`MOD+MOD+KEY`** (see **`presentmon --help`**). Global hotkeys read the seat keyboard through evdev, not X11/Wayland focus—see [Requirements](#requirements) for the **`input`** group and permission setup.

Toggle segments use **`_001`**, **`_002`**, … before `_frames.csv` / `_summary.txt`.

## Steam daemon mode (`--steam`)

Start **presentmon** and **Steam** together (no `--` child):

```bash
./presentmon --steam --summary --outname ./steam-session
```

Quit any existing Steam client first, or **presentmon** will refuse to start. Launch games from the Steam UI or **`steam -applaunch <AppId>`** in another terminal.

**Signals** (to the **presentmon** pid):

| Signal | Effect |
|--------|--------|
| **SIGINT** | Stop Steam and exit **presentmon** |
| **SIGUSR1** | Toggle capture when `--capture-signals` is set |
| **SIGHUP** | End active game only (daemon stays up); ignored in spawn mode |

Do not use **`steam -applaunch`** as the child when Steam is already running on the seat. In **`--steam`** mode, launch native and Proton titles from the Steam UI or **`steam -applaunch`** as usual—no extra environment variables are required.

## Output files

Prefix = child executable basename, or **`--outname`** (may include a directory):

- **`<prefix>_frames.csv`** — per-present data (always written)
- **`<prefix>_summary.txt`** — with **`--summary`**

## Telemetry

Most columns use `/proc` and `/sys`. Extra setup:

- **`cpu_power`** — Intel RAPL. From this package:  
  `sudo ./extras/telemetry/install-powercap-rapl-permissions.sh`  
  Re-login or **`newgrp powercap`** if needed; verify readability of `energy_uj` under `/sys/class/powercap/intel-rapl/`.
- **`gpu_load`**, **`gpu_vram_used`**, **`vram_used_bytes`** — Intel fdinfo via the capture child (allow a few seconds after start).
- **`gpu_vram_total`** (**GPUMemTotalSize** in frame CSV) — Intel i915/Xe DRM memory-region query, with hwmon `mem_info_vram_total` as fallback.
- **`gpu_temp`**, **`gpu_power`**, **`gpu_core_clock`** — Intel hwmon POC scope.
- **`gpu_mem_clock`** (**VRAMFrequency** in frame CSV) — usually empty on Intel Arc.

**Work in progress:** GPU telemetry still varies by distro, driver, and GPU. These frame CSV columns are often missing or unhelpful depending on environment:

- **GPUTemperature**
- **GPUFrequency**
- **GPUUtilization** — column is present but values are often all zero

If RAPL is unreadable, the summary may note **`cpu_power_w: unavailable`**.

## Version

```bash
./presentmon --version
```

Shows semver (including beta suffix when built as a beta drop), git commit, build time, compiler, and target triplet.

## Help

```bash
./presentmon --help
```
