# Design

## Context

See [proposal.md](proposal.md) for motivation and [specs/frame-generation-multiplier/spec.md](specs/frame-generation-multiplier/spec.md) for the behavioral requirements.

PresentMon's metrics pipeline flows through five layers:
1. **ETW Ingestion (`PresentData`)**: Populates `PresentEvent::Displayed` entries with `{FrameType, screenTime}` pairs (`NotSet`, `Unspecified`, `Application`, `Repeated`, `Intel_XEFG`, `AMD_AFMF`, `AMD_FSR_FG`).
2. **Metrics Core (`IntelPresentMon/CommonUtilities/mc`)**: `UnifiedSwapChain` feeds `FrameData` into `DisplayFrameQueue`, which already buffers non-app rows in `openTimelineRows_` until a closing displayed application frame (`IsAppAnchor_`) arrives and resolves the interval. `ComputeMetricsForReadyDisplayRow` converts each `ReadyDisplayRow` into a `FrameMetrics` struct, and `FrameMetricsMemberMap.h` maps `PM_METRIC` IDs to `FrameMetrics` fields.
3. **API & Introspection (`PresentMonAPI2`, `Interprocess`, `metrics.csv`)**: `PresentMonAPI.h` defines `PM_METRIC`, `PM_UNIT`, and `PM_API_VERSION_MINOR`. `Interprocess` registers metric/unit metadata in `MetricList.h`, `UnitList.h`, `EnumUnit.h`, and `UniversalMetricAvailability.h` (validated at compile time by `MetadataValidators.cpp`), while `metrics.csv` generates `EnumMetric.h`.
4. **Middleware (`PresentMonMiddleware`)**: `FrameMetricsSource` stores per-swap-chain `FrameMetrics` ring buffers. `QueryValidation` automatically enforces `PM_METRIC_TYPE_DYNAMIC` vs `PM_METRIC_TYPE_FRAME_EVENT`, and `DynamicMetricBinding` + `DynamicStat` automatically aggregate any `FrameMetrics` field bound in `FrameMetricsMemberMap.h` over a query window (ignoring `NaN` for `AVG`/`MIN`/`MAX`/percentiles, and selecting the nearest row for point stats `NEWEST_POINT`/`MID_POINT`).
5. **Capture Application Overlay (`Core`, `AppCef`)**: Introspection drives metric discovery in the Vue UI (`AppCef`) and widget construction in `Core` (`MetricFetcherFactory`, `DynamicPollingFetcher`, `ReadoutElement`, `GraphElement`). Currently `MetricFetcher::ReadStringValue` and `GraphElement::Draw_` format all numeric values with up to 2 fractional digits (e.g., `2.00`).

## Goals / Non-Goals

**Goals:**
- Compute exact per-app-interval frame generation multipliers inside `DisplayFrameQueue` using explicit displayed generated frame types, requiring zero changes to ETW ingestion or IPC frame transport (`FrameData` already carries `displayed`).
- Ensure every `FULL_STATS` operation (`AVG`, `MIN`, `MAX`, percentiles, `MID_POINT`, `NEWEST_POINT`) returns valid, glitch-free multiplier values under both 1X and multi-frame generation (2X/3X/4X+).
- Integrate cleanly with PresentMon's introspection-driven middleware and overlay architecture via a new `PM_UNIT_MULTIPLIER` unit and `PM_METRIC_FRAME_GENERATION_MULTIPLIER` metric.
- Render whole-integer multiplier readouts (both in readout widgets and graph legend readouts) while keeping the underlying metric numeric (`double`) for API consumers and graph plotting.

**Non-Goals:**
- Adding new ETW providers or vendor-specific frame types (e.g., NVIDIA DLSS-FG ETW detection is out of scope; the metric operates on the existing explicit `FrameType` enum values).
- Exposing `PM_METRIC_FRAME_GENERATION_MULTIPLIER` in frame-event queries, Capture App raw CSV (`RawFrameDataMetricList.h`), or Console App CSV (`PresentMon/CsvOutput.cpp`).
- Modifying `DynamicStat` to introduce custom rounding or string-typed dynamic metrics.

## Decisions

### 1. Compute Multiplier at Interval Closure in `DisplayFrameQueue`
- **Decision:** Add `double frameGenerationMultiplier = MissingFrameMetricValue()` to both `ReadyDisplayRow` and `FrameMetrics`. Introduce a helper `IsExplicitGeneratedFrameType_(FrameType)` returning `true` only for `FrameType::Intel_XEFG`, `FrameType::AMD_AFMF`, and `FrameType::AMD_FSR_FG`. When `DisplayFrameQueue::ResolveIntervalAndHoldForLookahead_` closes a displayed app-to-app interval (`intervalRows`), count rows where `pending.row.isDisplayed && IsExplicitGeneratedFrameType_(pending.row.frameType)` and compute `multiplier = 1.0 + (double)generatedCount`.
- **Rationale:** `DisplayFrameQueue` already defines the exact displayed app-to-app interval boundary for animation error calculation. Counting directly at interval closure guarantees exact integer multipliers per application frame with no extra buffering layer and immediately tracks dynamic MFG changes (e.g., 2X -> 3X -> 4X -> 1X).
- **Alternatives Considered:**
  - *Windowed ratio (`FPS-Display / FPS-App`) in `PresentMonMiddleware`*: Rejected because it loses exact per-interval counts, lags on dynamic MFG transitions, and produces noisy fractional ratios under pacing jitter.
  - *Counting in `SwapChainCoreState`*: Rejected because `DisplayFrameQueue` already holds the ordered interval rows and handles lookahead and not-displayed rows cleanly.

### 2. Populate Multiplier on Every Displayed Row in a Closed Interval
- **Decision:** Assign the interval's computed `frameGenerationMultiplier` to **every displayed row** in `intervalRows` (the closing displayed app anchor and all displayed rows in that interval), while leaving not-displayed rows and incomplete pre-first-anchor / abandoned source-transition rows as `MissingFrameMetricValue()` (`NaN`). For the first observed displayed app anchor (`PublishFirstTimelineOrigin_`) and source-transition origin (`PublishSourceTransition_`), set `frameGenerationMultiplier = 1.0` on the origin app row so the initial displayed frame reports `1X` rather than missing/zero. In V1 (`ComputeMetricsForPresent`), set `1.0` for displayed app frames and `MissingFrameMetricValue()` otherwise.
- **Rationale:** Under 4X frame generation, 75% of `FrameMetrics` rows in the swap-chain ring buffer are generated rows. `DynamicStatPoint_` (`PM_STAT_NEWEST_POINT`, `PM_STAT_MID_POINT`) samples a single `FrameMetrics` row via `SwapChainState::NearestIndex(point)` and writes `0.0` if that row is `NaN`. Populating the interval multiplier on all displayed rows in the closed interval guarantees that point stats never hit `NaN` (preventing spurious `0X` flickers), while steady-state `AVG`/`MIN`/`MAX`/percentiles remain exact (`1`, `2`, `3`, `4`). Not-displayed rows stay `NaN` so they are ignored by `DynamicStatSampleAdapter<double>::HasValue`.
- **Alternatives Considered:**
  - *Populate only on the closing app anchor row and leave generated rows `NaN`*: Rejected because `PM_STAT_NEWEST_POINT` and `PM_STAT_MID_POINT` would frequently sample generated rows and output `0` (`0X`).
  - *Modify `FrameMetricBinding_` to skip `NaN` during point sampling*: Rejected as unnecessary middleware complexity when every displayed row in a closed interval naturally belongs to that interval's multiplier.

### 3. Store as `double` (`PM_DATA_TYPE_DOUBLE`) with `PM_METRIC_TYPE_DYNAMIC` and `PM_UNIT_MULTIPLIER`
- **Decision:**
  - Append `PM_METRIC_FRAME_GENERATION_MULTIPLIER` before `PM_METRIC_COUNT_` in `PresentMonAPI.h` and register it in `MetricList.h` with `PM_METRIC_TYPE_DYNAMIC`, `PM_UNIT_MULTIPLIER`, `PM_DATA_TYPE_DOUBLE`, `PM_DATA_TYPE_DOUBLE`, `0`, `PM_DEVICE_TYPE_INDEPENDENT`, `FULL_STATS`.
  - Add `PM_METRIC_FRAME_GENERATION_MULTIPLIER` to `UniversalMetricAvailability.h` (`PM_METRIC_AVAILABILITY_AVAILABLE`, `1`), `FrameMetricsMemberMap.h` (mapping to `&FrameMetrics::frameGenerationMultiplier`, no reciprocation), and `metrics.csv` (`IPM_ONLY = 1`, name `MFG`).
  - Append `PM_UNIT_MULTIPLIER` to `PM_UNIT` in `PresentMonAPI.h`, `UnitList.h` (`PM_UNIT_MULTIPLIER`, base `PM_UNIT_MULTIPLIER`, scale `1.`), and `EnumUnit.h` (`"Multiplier"`, short name `"X"`).
  - Increment `PM_API_VERSION_MINOR` from `5` to `6`.
- **Rationale:** Matches existing dynamic-only FPS metrics (`PM_METRIC_APPLICATION_FPS`, `PM_METRIC_DISPLAYED_FPS`). `PM_DATA_TYPE_DOUBLE` natively supports `MissingFrameMetricValue()` (`NaN`) filtering in `DynamicStat` and works across all `FULL_STATS` operations (`AVG`, percentiles, `MIN`, `MAX`, point stats) without needing new `DynamicStat` template instantiations or `QueryValidation` special cases. `PM_METRIC_TYPE_DYNAMIC` causes `QueryValidation` to automatically reject frame-event queries, and omitting it from `RawFrameDataMetricList.h` excludes it from default raw CSV captures.
- **Alternatives Considered:**
  - *`uint32_t` field on `FrameMetrics`*: Rejected because integers have no `NaN` sentinel to exclude dropped/incomplete rows from `AVG`/`MIN`/`MAX`/percentiles (`0` would skew averages and minimums).
  - *`PM_DATA_TYPE_ENUM` with fixed `1X..6X` keys*: Rejected because enums cannot be graphed, do not support `FULL_STATS`, and require API changes for higher multipliers.

### 4. Whole-Integer Overlay Formatting Driven by `PM_UNIT_MULTIPLIER`
- **Decision:** Keep the raw numeric value intact in `ReadValue()` (so graphs plot exact values), and add whole-integer formatting in `Core` when a metric's unit is `PM_UNIT_MULTIPLIER`:
  - In `DynamicPollingFetcher` (initialized from `introRoot.FindMetric(qel.metric)`), record `bool roundToInteger_` when `metric.GetPreferredUnitHint() == PM_UNIT_MULTIPLIER` (or `metric.GetUnit() == PM_UNIT_MULTIPLIER`). When true, `ReadStringValue()` formats `std::format(L"{:.0f}", std::round(*val))` instead of delegating to `MetricFetcher::ReadStringValue()`'s 2-decimal formatter.
  - Propagate a matching `bool roundToInteger` flag from `MetricFetcherFactory::MetricInfo` into `GraphLinePack` so `GraphElement::Draw_` also formats the graph title/legend live value readout as a whole integer (`std::format(L"{:.0f}", std::round(v))`) for `PM_UNIT_MULTIPLIER`.
- **Rationale:** Ties integer formatting cleanly to the unit metadata (`PM_UNIT_MULTIPLIER`) rather than hardcoding metric IDs in the renderer, works consistently across both readout widgets (`ReadoutElement`) and graph legend readouts (`GraphElement`), and requires no Vue UI (`AppCef`) changes because `AppCef` discovers the metric, name (`MFG`), unit (`X`), stats, and `numeric: true` automatically via introspection.
- **Alternatives Considered:**
  - *Format all integer-valued floats without decimals globally*: Rejected because existing metrics (like FPS or ms timings) expect fixed-width decimal formatting to avoid layout jitter in the overlay.

## Risks / Trade-offs

- **[Mid-transition `AVG` weighting]** -> During a window containing a dynamic transition (e.g., 2X switching to 4X), populating `frameGenerationMultiplier` on every displayed row weights the `AVG` stat by displayed frames rather than app frames (e.g., 4X intervals emit twice as many displayed rows as 2X intervals). Mitigation: Steady-state values and `MIN`/`MAX`/`NEWEST_POINT`/`MID_POINT` are unaffected, and overlay readouts round to whole integers; if exact app-interval-weighted transition averages are ever desired later, `DynamicStatPoint_` can be taught to skip `NaN` rows without changing the public API.
- **[AMD AFMF `Repeated` frame sequences]** -> Some AMD AFMF driver versions emit `Repeated` entries alongside `Application` entries (handled in `UnifiedSwapChain::SanitizeDisplayedRepeatedPresents`). Per spec, only explicit generated frame types (`Intel_XEFG`, `AMD_AFMF`, `AMD_FSR_FG`) are counted, so `FrameType::Repeated` will not increment the multiplier. Mitigation: Explicitly covered by unit tests and documented; if AMD driver traces require treating multi-`Repeated` patterns differently in the future, only `IsExplicitGeneratedFrameType_` / queue classification needs an update.
- **[Middleware / Service / Loader version alignment]** -> Incrementing `PM_API_VERSION_MINOR` to `6` and appending to `PM_METRIC` and `PM_UNIT` preserves binary compatibility for existing enum values (`PM_METRIC_COUNT_` shifts, existing enumerators keep their numeric IDs), while signaling the additive API surface to clients checking API version. Mitigation: Append new enum values strictly at the end of `PM_METRIC` (just before `PM_METRIC_COUNT_`) and `PM_UNIT`, and verify existing API/version/introspection tests.
- **[No-displayed-frame window on `DynamicQuery`]** -> If a query window contains only dropped frames (`NaN` multiplier) or zero frames, `DynamicStat` writes `0.0` (standard behavior across all PresentMon dynamic metrics), and `DynamicQuery`'s frame-metric cache preserves the last valid frame metric when no new frames arrive. Mitigation: Matches existing PresentMon dynamic metric behavior (e.g., `PM_METRIC_APPLICATION_FPS`).
