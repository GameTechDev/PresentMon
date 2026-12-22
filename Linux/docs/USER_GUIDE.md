# presentmon user guide

Command-line monitor for Vulkan application performance on Linux. It captures **present API intervals** and session **FPS**, and can write **CSV** and **summary** files.

## Requirements

- **glibc 2.35 or newer** (Ubuntu 22.04 is the oldest supported Ubuntu; Debian 12+, Arch, CachyOS, Bazzite, and SteamOS also work). Check with `getconf GNU_LIBC_VERSION`. The release package bundles its own C++ runtime, so no separate libstdc++ is needed. `install.sh` refuses to install on an older glibc.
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

By default the layer path is **`<presentmon-exe-dir>/vklayer`**. Override with **`--framework-path`** if needed. **`--graphics-api auto|vulkan`** selects the injection runtime (both mean the Vulkan layer today; `opengl` is rejected because that runtime is not installed yet). Every injected process connects back to one recorder socket advertised in **`PMON_IPC_SOCKET`**; a runtime from another PresentMon build is refused at connect (`ipc.hello.rejected`, `status=build_mismatch`) and the capture fails with that cause.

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
- **`--keep-first-frame`**: retain each swap chain's first frame in the CSV with `NA` for `msBetweenPresents`. Without it, a frame with no interval is omitted. The summary `frames:` count always equals the number of CSV data rows; presents before the recording window are not counted in either.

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

## Performance overlay (`--overlay`) — preview

```bash
./presentmon --overlay --duration 30 --outname ./capture -- /path/to/vulkan-app --args
```

**`--overlay`** draws a small translucent panel in the top-left corner of the application's window, rendered inside the application by the PresentMon Vulkan layer just before each frame is shown:

```text
PresentMon
Frametime  16.67 ms (60.0 FPS)
GPU        48 %
GPU temp   51 C
CPU        12 %
CPU temp   44 C
```

- **Frametime / FPS** are the average present-to-present interval over a 0.5 s window, computed by presentmon from the same present records that fill the CSV (**msBetweenPresents**), and FPS is `1000 / frametime`.
- **GPU / CPU utilization and temperature** are the same values that fill the **GPUUtilization**, **GPUTemperature**, **CPUUtilization**, and **CPUTemperature** CSV columns.
- The frame-time graph plots recorder-published frame-time series; axis bounds come from the retained graph window (milliseconds, default 5000).
- Capture and CSV output are unchanged; the overlay is drawn after the present timing PresentMon measures is decided, but it does add a small amount of GPU work to each frame.
- Only the **locked game** (the process PresentMon is capturing) draws the panel. Other Vulkan processes started under **presentmon** (launchers, helpers, Steam client windows in **`--steam`** mode) load the layer but stay untouched. The panel appears a moment after lock-on and disappears when that game's capture ends.
- Preview limitations: Vulkan applications only; one window per application (the first swap chain in each present); the panel is not drawn when the application presents from a queue without graphics support.

Use **`--framework-log <file>`** to see overlay status lines (`overlay: selected as the locked target`, `overlay initialized`, series schema/points applied) when troubleshooting.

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

### Machine-readable logs and IPC health

Use **`--log stderr|PATH|off`** to select the recorder log destination. The default is
`stderr`; a path writes the recorder log directly to that file, and `off` disables
it. **`--log-format jsonl`** writes one JSON object per line with `ts`,
`mono_ns`, `severity`, `component`, `event`, `message`, `pid`, `tid`, and
optional `fields`. Select the format explicitly with **`--log-format`**.

The layer has the corresponding **`--framework-log stderr|PATH|off`** and
**`--framework-log-format text|jsonl`** options. Its defaults follow the recorder log
level and format, but its destination defaults to `stderr` independently of
**`--log`**. Setting **`--log PATH`** does not redirect the layer log. Recorder and
layer logs are independent streams; use separate paths when both are needed.

At the end of every segment the recorder emits the stable **`segment.ipc`** event.
Counter fields (rejections, loss, gaps, present and per-pid ingest, locks) are
growth since the previous `segment.ipc` event, or since the capture started for
the first one, so activity during **`--delay`** warmup, before lock-on, and
between toggled segments is reported once, in the next event. Connection count
fields, **`lock_mode`**, and **`max_queued_bytes`** describe the current state
or the peak over that same interval. Its fields include:

- **`layer_reported_drops`** and **`sequence_gaps`** for lost Frame records.
- **`max_queued_bytes`** for the peak unread Frame-socket backlog during that
  interval.
- **`peer_rejected`**, **`rejected_protocol`**, **`rejected_build`**,
  **`rejected_channel`**, and **`protocol_errors`** for refused or invalid
  connections.
- **`presents_received`**, **`presents_ingested`**, **`frame_pids`**, and the
  presenter lock fields for capture attribution.
- **`overlay_sends_dropped`** for recorder-to-layer Overlay records.

The event is warning severity when it reports loss, a rejection, a protocol
error, or a Frame backlog above 8192 bytes. Parse this event after the run for
IPC health; snapshots do not report transport health.

The Vulkan layer logs these events in each captured process:

- **`framework.describe`** (debug): logged once when features are composed (`reason: composition`) and again for each device (`reason: device_created`, with `context_id`). `fields.modules` lists the installed modules in order. `fields.hooks` gives each hook's subscribers. `fields.intercepts` gives each Vulkan entry point's `core_required`, `subscribed`, `downstream_available`, and `returned` (`detour` or `downstream`). Without `--overlay`, `MutatePresentAugment` and the swapchain edit and lifecycle hooks have no subscribers.
- **`ctx.observed`** / **`ctx.destroyed`**: a device, identified by `context_id`.
- **`surface.observed`** / **`surface.destroyed`**: a swapchain, identified by `surface_id`, with its size, format, and usage when created and its present count when destroyed. A recreated swapchain always gets a new `surface_id`, even if the driver reuses the handle. `untracked: true` marks a swapchain first seen at present because its creation was not intercepted. `leaked: true` (warn) marks a swapchain the application never destroyed before destroying its device.
- **`present.observed`** (only with `--framework-log-level trace`): one per presented swapchain, with `surface_id`, a 1-based `serial`, and the downstream present duration.
- **`edit.applied`** (debug) / **`edit.conflict`** (warn): changes a feature asked the layer to make, such as the overlay adding swapchain color-attachment usage. A conflict means the request was refused, for example because the surface does not support the usage, and was not applied. Structures a feature adds to each present are logged when that pattern changes, not on every frame.
- **`adapter.exception`** (error): a feature threw from a hook. The layer keeps running and the other features are unaffected. `occurrence` counts throws from that hook, and repeats are logged only at powers of two.

Example: `--framework-log-format jsonl --framework-log-level debug --framework-log layer.jsonl`, then `grep '"framework.describe"' layer.jsonl`.

To compare two captures, run
`scripts/compare-captures.py A B --recorder-log B_recorder.jsonl`, where A and B are
`--outname` stems and the recorder log came from
`--log B_recorder.jsonl --log-format jsonl`. It checks frame count, frame-time
median and p99, column emptiness, and the final `segment.ipc` event. The recorder
log must contain a `segment.ipc` JSONL event: the comparison fails when it is
missing or when the final event has `warn` severity. The event severity is the
IPC-health verdict; the comparison does not reinterpret individual fields.

`PMON_TEST_IPC_STALL_MS=<ms>` (test only) makes the recorder sleep after every Frame channel record so you can exercise backpressure. It logs a warning when set.

### Present-correlated snapshots (`--enable-snapshot`, `--agent-mode`, `snapshot`, `dump`)

**`--enable-snapshot`** is a boolean capture flag that turns on only the snapshot
capability. It enables the Inspection channel and pixel capture before the target
creates its swapchains and opens a same-user remote control socket
(`@pmon/remote/<pid>/...`). No file is written: `snapshot` and `dump` find the
socket on their own.

**`--agent-mode`** enables all agent facilities. Today that is the snapshot
capability, so it implies `--enable-snapshot`; future agent facilities will be
added under it. Pass either flag, or both, to make `snapshot` available. Without `--agent-mode` only the composed image is served, and `dump` is refused.

During the run, request output from another terminal as the same user:

```bash
presentmon snapshot --outname snapshot/
presentmon dump -a --outname dump/run1
```

`snapshot` and `dump` connect to the only live capture of your user. If several
captures are running, they fail and list each one's pid and command line; close
all but one and retry. There are no endpoint flags.

`--outname` is required and names the output. Every file is `<name>_<item>.<ext>`,
and the directory part is created when needed. `--outname snapshot/` (trailing
slash) writes `snapshot/composed.png` with no prefix. `--outname dump/run1` writes
`dump/run1_manifest.json`, `dump/run1_ui-tree.json`, and so on. `--outname yikes`
writes `yikes_composed.png` in the current directory. Breaking change: `--out`
is renamed `--outname`, and the separator is now `_` (`--outname snapshot` writes
`snapshot_composed.png`; use `snapshot/` for a directory).

`snapshot` writes only `composed.png`, the image sent to present, with no
manifest. `dump` (agent mode only) writes the items its flags select:
`--composed`, `--swapchain`, `--overlay-image`, `--ui-tree` (JSON only),
`--metrics`, and `--manifest`. `-a` (`--all`) selects every item best effort:
items this capture cannot produce are reported as unavailable. `--overlay` is
needed for `--overlay-image`, `--ui-tree`, and `--metrics`. `--manifest` (implied
by `--all`) writes `manifest.json`. `dump` with no item flag fails.

`--outname` is required. The request is armed for one present, so the UI tree,
metrics, and images share the same surface and present serial. A `dump -a` bundle
under `--overlay --agent-mode` contains:

```text
manifest.json
ui-tree.json
metrics.json
swapchain.png
overlay.png
composed.png
```

`swapchain.png` is the application image, `overlay.png` is the PresentMon
augmentation on transparent, and `composed.png` is the image sent to present.
The manifest records the request, build, correlated present, files, inspection
results, and any `partial_failures`. A request can be partial when no target is
locked, a surface is protected or otherwise uncapturable, captures are already
in flight, or the request times out.

Snapshots are for present-correlated UI and pixel verification only. They do
not stream logs, expose capture-listener health, advertise client-selectable
features, or change overlay state. Use the recorder and layer JSONL logs
for runtime evidence and the final `segment.ipc` recorder event for IPC health.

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
