# Proposal

## Why

PresentMon currently uses incoming frame-type metadata (`FrameType`) to separate application-rendered frames from driver/SDK-generated frames when computing FPS metrics (`FPS-App`, `FPS-Display`, `FPS-Presents`), but it does not report the active frame generation multiplier. Users evaluating single- and multi-frame generation (MFG) technologies need a live overlay readout (matching NVIDIA FrameView's MFG metric) that reports the current multiplier (for example `1X` when off, `2X` when 1 generated frame is produced per application frame, `3X` for 2 generated frames, etc.).

## What Changes

- Track the exact number of explicitly generated frames (`Intel_XEFG`, `AMD_AFMF`, `AMD_FSR_FG`) produced per application-frame interval in the metrics pipeline, computing the frame generation multiplier as `1 + generatedFrameCount` (reporting `1` when frame generation is off).
- Add a new numeric, dynamic-only PresentMon API metric (`PM_METRIC_FRAME_GENERATION_MULTIPLIER` or equivalent final symbol name) with display name `MFG` (`IPM_ONLY = 1`, exposed on dynamic queries and the overlay, excluded from raw per-frame CSV output since `FrameType` is already logged per frame).
- Add a new multiplier unit (`PM_UNIT_MULTIPLIER`, short name `"X"`) to PresentMon introspection metadata so multiplier values render with an `X` suffix.
- Format whole-integer multiplier readouts on the Capture Application overlay without unnecessary fractional decimal places (for example `1X`, `2X`, `3X`, `4X`).
- Increment `PM_API_VERSION_MINOR` in `PresentMonAPI.h` from `5` to `6` to reflect the additive API/introspection change (new metric and unit).

## Capabilities

### New Capabilities

- `frame-generation-multiplier`: Computes per-application-frame-interval frame generation multipliers from explicit generated frame types, exposes the multiplier as a dynamic-only API metric (`MFG`) with multiplier unit (`X`), and renders whole-integer multiplier readouts in the overlay.

### Modified Capabilities

<!-- None: no existing capabilities in openspec/specs/ yet. -->

## Impact

- **Metrics Core (`IntelPresentMon/CommonUtilities/mc`)**: `MetricsTypes`, `DisplayFrameQueue`, `MetricsCalculator`, and `FrameMetricsMemberMap` to track generated-frame counts per app-frame interval and store the resulting multiplier on `FrameMetrics`.
- **Public API & Introspection (`IntelPresentMon/PresentMonAPI2`, `IntelPresentMon/Interprocess`, `IntelPresentMon/metrics.csv`)**: New `PM_METRIC_*` enumerator, new `PM_UNIT_MULTIPLIER` enumerator and unit metadata, `MetricList.h`, `UniversalMetricAvailability.h`, `metrics.csv`, and `PM_API_VERSION_MINOR` bump (`3.5` -> `3.6`).
- **Middleware (`IntelPresentMon/PresentMonMiddleware`)**: Dynamic query binding and stat aggregation for the new dynamic metric (no raw frame-event CSV wiring required).
- **Capture Application Overlay (`IntelPresentMon/Core`, `IntelPresentMon/AppCef`)**: Introspection-driven availability in the UI and whole-integer readout formatting for the multiplier unit on the overlay.
- **Tests (`IntelPresentMon/UnitTests`, `IntelPresentMon/PresentMonAPI2Tests`)**: Unit and integration tests covering FG-off (`1X`), 2X/3X/4X intervals, dynamic multiplier changes, non-generated frame types, and API/introspection validation.
