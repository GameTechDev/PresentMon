# PresentBench2 (Linux)

In-tree Vulkan presenting workload for PresentMon-Linux validation. The default
scene is an untextured, depth-tested cube rotating on three axes with ambient
plus two restrained point lights. Supports native Wayland and XCB (X11/XWayland)
surfaces so present-timing and WSI experiments can target either path. Windows
are fixed-size in this first implementation.

## Build

Built by default with `PMON_BUILD_PRESENTBENCH2=ON` (part of the product tree;
not packaged by `deploy-presentmon.sh`).

```bash
cmake --preset clang-debug
./scripts/build-product.sh
# binary: build/clang-debug/presentbench2
```

Requires system packages: `libvulkan-dev`, `libwayland-dev`, `wayland-protocols`,
`libxcb1-dev`. Checked-in SPIR-V lives in `include/PresentBench2/scene/CubeShadersSpirv.h`.
After editing GLSL in `CubeShaders.h`, regenerate with:

```bash
python3 scripts/generate-presentbench2-spirv.py
```

## CLI

| Area | Examples |
|------|----------|
| WSI | `--wsi auto\|wayland\|xcb` (auto prefers Wayland when `WAYLAND_DISPLAY` is set) |
| Device | `--device <index>` |
| Swap / present | `--width`, `--height`, `--buffer-count`, `--vk-mode immediate\|mailbox\|fifo\|fifo-relaxed` |
| Timing | `--frame-sleep` (ms target interval), `--coarse-frame-wait`, `--frame-count`, `--duration-s`, `--frames-in-flight` |
| Workload | `--clears-per-frame`, `--cpu-busy-ms`, `--gpu-load` |
| Control / output | `--enable-stdio-control`, `--result-json`, `--describe-capabilities`, `--enable-validation-layer`, `--log` |

### Vulkan validation-layer usage

For the time being, do not combine PresentMon capture with
`--enable-validation-layer`. PresentMon configures the child process to load its
capture layer from the PresentMon layer directory, which can prevent the Vulkan
loader from discovering the system `VK_LAYER_KHRONOS_validation` manifest.
Validate the two paths separately:

- Run PresentBench2 directly with `--enable-validation-layer` to check the
  workload and swapchain for Vulkan validation errors.
- Run PresentBench2 under `presentmon` without `--enable-validation-layer` to
  validate PresentMon capture, IPC, and reporting.

A successful run of each path is currently the supported validation procedure.
It does not prove that the PresentMon layer interoperates correctly with other
explicit Vulkan layers.

## Control protocol

When `--enable-stdio-control` is set, commands use the same framing as PresentMon
service tests:

- request: `%ping`
- response: `%%{ping-ok}%%`

Commands: `ping`, `capabilities`, `status`, `wait-for-frame`, `quit`.

With control enabled the process stays alive after the frame run finishes until
`quit`, so agents can read the final status.

## Metric coverage notes

| Path | Mechanism |
|------|-----------|
| Present/CPU/GPU/display | Vulkan presents via Wayland or XCB WSI |
| GPU utilization | `--gpu-load N` fragment busy loop (push constant) |
| CPU busy | `--cpu-busy-ms` |
| Frame pacing | `--frame-sleep` with absolute `clock_nanosleep` + spin |
| Present-timing readiness | `--describe-capabilities` reports `VK_EXT_present_timing` / present_id2 / present_wait2 presence (observe/scheduling deferred) |

## Future work

- App-side `VK_EXT_present_timing` observe mode and ground-truth logs
- Target-time present scheduling and layer coordination
- Scriptable frametime schedules and cyclic workload waveforms
- Mid-run swap-chain recreation, multi-window / multi-swapchain

## Tests

- Unit (`[ci]`): pacing cadence, run status, cube scene math, frame-loop ordering (fake backend), control framing, CLI parsing, JSON writer
- Integration: Wayland and XCB end-to-end capture, result JSON, stdio control, pacing, GPU telemetry with `--gpu-load`
- Optional SPIR-V up-to-date test when `glslangValidator` or `glslc` is available
