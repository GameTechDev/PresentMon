# Tasks

## 1. Public API and Introspection Metadata

- [x] 1.1 Append `PM_METRIC_FRAME_GENERATION_MULTIPLIER` (before `PM_METRIC_COUNT_`) and `PM_UNIT_MULTIPLIER` to `IntelPresentMon/PresentMonAPI2/PresentMonAPI.h`, bump `PM_API_VERSION_MINOR` from `5` to `6`, and add `PM_METRIC_FRAME_GENERATION_MULTIPLIER` with `IPM_ONLY=1` and display name `MFG` to `IntelPresentMon/metrics.csv`; verify `EnumMetric.h` regenerates and `PresentMonAPI2` and `Versioning` targets build cleanly.
- [x] 1.2 Register `PM_UNIT_MULTIPLIER` in `IntelPresentMon/Interprocess/source/metadata/UnitList.h` and `EnumUnit.h` (`"Multiplier"`, short name `"X"`), and register `PM_METRIC_FRAME_GENERATION_MULTIPLIER` in `MetricList.h` (`PM_METRIC_TYPE_DYNAMIC`, `PM_UNIT_MULTIPLIER`, `PM_DATA_TYPE_DOUBLE`, `PM_DATA_TYPE_DOUBLE`, `0`, `PM_DEVICE_TYPE_INDEPENDENT`, `FULL_STATS`) and `UniversalMetricAvailability.h`; verify `Interprocess` (`MetadataValidators.cpp`) compiles cleanly and add metadata/introspection test assertions in `IntelPresentMon/UnitTests/MetricCapabilitiesTests.cpp` (or `IntelPresentMon/PresentMonAPI2Tests/IpcMcIntegrationTests.cpp`) confirming metric name `"MFG"`, unit `"X"`, `PM_METRIC_TYPE_DYNAMIC`, `FULL_STATS`, and API version `3.6`.

## 2. Metrics Core Interval Multiplier Calculation

- [x] 2.1 Add `double frameGenerationMultiplier = MissingFrameMetricValue()` to `ReadyDisplayRow` and `FrameMetrics` in `IntelPresentMon/CommonUtilities/mc/MetricsTypes.h`, propagate it in `MetricsCalculator.cpp` (including V1 default `1.0` for displayed app frames and `MissingFrameMetricValue()` otherwise), and map `PM_METRIC_FRAME_GENERATION_MULTIPLIER` to `&FrameMetrics::frameGenerationMultiplier` in `FrameMetricsMemberMap.h`; verify `CommonUtilities` builds cleanly.
- [x] 2.2 Implement `IsExplicitGeneratedFrameType_` (`Intel_XEFG`, `AMD_AFMF`, `AMD_FSR_FG`) and interval multiplier computation (`1.0 + displayedExplicitGeneratedCount`) in `IntelPresentMon/CommonUtilities/mc/DisplayFrameQueue.cpp`, assigning the interval multiplier to every displayed row in each closed interval, `1.0` on timeline/transition origin app anchors, and `MissingFrameMetricValue()` on dropped or incomplete rows; add unit tests in `IntelPresentMon/UnitTests/MetricsCore.cpp` covering 1X (FG off), 2X/3X/4X intervals, dynamic transitions (2X -> 3X -> 1X), dropped generated frame exclusion, `Unspecified`/`Repeated` exclusion, and `AMD_AFMF`/`AMD_FSR_FG` counting, and verify the `MetricsCore` unit tests pass.

## 3. Middleware Dynamic Query and Exclusion Verification

- [ ] 3.1 Verify `PresentMonMiddleware` binds `PM_METRIC_FRAME_GENERATION_MULTIPLIER` cleanly in `DynamicQuery` across `FULL_STATS` and rejects it in `PM_FRAME_QUERY` (`QueryValidation.cpp`), and confirm it is absent from `IntelPresentMon/Core/source/pmon/RawFrameDataMetricList.h`; add integration tests in `IntelPresentMon/PresentMonAPI2Tests/IpcMcIntegrationTests.cpp` validating dynamic polling (1X, 2X, 4X, transition, `NEWEST_POINT`/`MID_POINT` without `0X` flicker, `AVG`/`MIN`/`MAX`/percentiles) and frame-event query rejection (`PM_STATUS_QUERY_MALFORMED`), and verify the targeted tests pass.

## 4. Capture Application Overlay Whole-Integer Formatting

- [ ] 4.1 Update `IntelPresentMon/Core/source/pmon/metric/DynamicPollingFetcher.h` and `DynamicPollingFetcher.cpp` so metrics with unit `PM_UNIT_MULTIPLIER` format `ReadStringValue()` rounded to whole integers (`std::round`, zero fractional digits) while keeping `ReadValue()` numeric for graph series, and propagate the integer-rounding hint through `MetricFetcherFactory::MetricInfo`, `Overlay.cpp`, and `GraphElement.h`/`.cpp` so graph legend readouts also display whole integers; add unit tests verifying whole-integer formatting (`1.0` -> `"1"`, `2.0` -> `"2"`, `2.6` -> `"3"`, `4.0` -> `"4"`) and confirm `Core` builds and tests pass.

## 5. End-to-End Build and Regression Verification

- [ ] 5.1 Build all affected targets (`CommonUtilities`, `Interprocess`, `PresentMonAPI2`, `PresentMonMiddleware`, `PresentMonService`, `Core`, `UnitTests`, `PresentMonAPI2Tests`) and verify zero build errors.
- [ ] 5.2 Run the `UnitTests` and deterministic `PresentMonAPI2Tests` test suites (using isolated non-production pipe/shm/ETW names for any service-launching tests) and verify all new and existing tests pass.

## Workflow follow-up

- Archive the change (`openspec archive add-mfg-mulitplier-metric`) after implementation, test verification, and code review are complete.
- Verify the merged capability specification in `openspec/specs/frame-generation-multiplier/spec.md`.
