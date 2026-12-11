# Spec Delta

## Purpose

Tracks the active frame generation multiplier from explicit displayed generated frame types per application-frame interval, exposes it as a dynamic-only PresentMon API metric (`MFG`) with an `X` multiplier unit, and formats overlay readouts as whole integers.

## ADDED Requirements

### Requirement: Per-interval frame generation multiplier calculation
The system SHALL compute the frame generation multiplier for each displayed application-frame interval as `1` plus the count of displayed generated frames observed between consecutive displayed application frames, reporting `1` when no generated frames are displayed in the interval.

#### Scenario: Frame generation inactive reports 1X
- **WHEN** consecutive displayed application frames arrive with no displayed generated frames between them
- **THEN** the computed frame generation multiplier for the interval is `1`

#### Scenario: Single generated frame per application frame reports 2X
- **WHEN** one displayed `Intel_XEFG` frame occurs in a displayed application-frame interval
- **THEN** the computed frame generation multiplier for the interval is `2`

#### Scenario: Multiple generated frames per application frame report N+1 multiplier
- **WHEN** three displayed `Intel_XEFG` frames occur in a displayed application-frame interval
- **THEN** the computed frame generation multiplier for the interval is `4`

#### Scenario: Dynamic multiplier transitions update per interval
- **WHEN** a workload transitions from 1 displayed generated frame per application frame to 2 displayed generated frames per application frame and then back to 0
- **THEN** the computed multiplier transitions from `2` to `3` and then to `1` across the corresponding intervals

### Requirement: Explicit generated frame type and display filtering
The system SHALL count only displayed frames whose frame type is an explicit generated frame type (`Intel_XEFG`, `AMD_AFMF`, or `AMD_FSR_FG`) and SHALL exclude not-displayed (dropped) frames and non-generated frame types (`Application`, `NotSet`, `Unspecified`, `Repeated`) from the generated frame count.

#### Scenario: Dropped generated frames are excluded
- **WHEN** a generated frame with type `Intel_XEFG` is discarded and not displayed during an application-frame interval that has one other displayed `Intel_XEFG` frame
- **THEN** only the displayed generated frame is counted and the computed multiplier is `2`

#### Scenario: Non-generated frame types do not increment the multiplier
- **WHEN** displayed frames with type `Unspecified` or `Repeated` occur between displayed application frames with no explicit generated frame types
- **THEN** those frames are not counted as generated frames and the computed multiplier is `1`

#### Scenario: Supported explicit generated frame types are recognized
- **WHEN** displayed generated frames arrive with type `AMD_AFMF` or `AMD_FSR_FG` between displayed application frames
- **THEN** each displayed frame of those types increments the interval generated frame count by `1`

### Requirement: Dynamic-only API metric and multiplier unit metadata
The system SHALL expose `PM_METRIC_FRAME_GENERATION_MULTIPLIER` as a numeric `PM_METRIC_TYPE_DYNAMIC` device-independent metric with display name `"MFG"`, unit `PM_UNIT_MULTIPLIER` (short name `"X"`), `FULL_STATS` availability, and `PM_API_VERSION_MINOR` incremented from `5` to `6`.

#### Scenario: Introspection exposes metric, unit, and full stats
- **WHEN** a client queries PresentMon introspection metadata
- **THEN** `PM_METRIC_FRAME_GENERATION_MULTIPLIER` is listed with type `PM_METRIC_TYPE_DYNAMIC`, name `"MFG"`, unit `PM_UNIT_MULTIPLIER` (short name `"X"`), `PM_DEVICE_TYPE_INDEPENDENT`, availability `PM_METRIC_AVAILABILITY_AVAILABLE`, and all `FULL_STATS` statistical operations

#### Scenario: Dynamic query aggregates multiplier samples
- **WHEN** a client registers and polls a dynamic query for `PM_METRIC_FRAME_GENERATION_MULTIPLIER` using any `FULL_STATS` stat (such as `PM_STAT_NEWEST_POINT`, `PM_STAT_MID_POINT`, `PM_STAT_AVG`, `PM_STAT_MIN`, `PM_STAT_MAX`, or percentiles)
- **THEN** the dynamic query succeeds and returns the aggregated multiplier value over the query window

#### Scenario: Frame-event queries and raw CSV exclude the metric
- **WHEN** a client attempts to register `PM_METRIC_FRAME_GENERATION_MULTIPLIER` in a frame-event query or captures a default raw per-frame CSV
- **THEN** frame-event query validation rejects the dynamic-only metric and the default raw per-frame CSV does not include a multiplier column

### Requirement: Whole-integer multiplier overlay readout formatting
The Capture Application overlay SHALL render `PM_METRIC_FRAME_GENERATION_MULTIPLIER` readout values rounded to whole integers with the `"X"` unit and without fractional decimal places, while keeping the metric numeric for graphing.

#### Scenario: Overlay readout shows whole integer when FG is off
- **WHEN** the overlay displays a readout for `MFG` while frame generation is inactive (`1`)
- **THEN** the readout renders `1` with unit `X` (not `1.00`)

#### Scenario: Overlay readout shows whole integer when FG is active
- **WHEN** the overlay displays a readout for `MFG` during 2X or 4X frame generation
- **THEN** the readout renders `2` with unit `X` or `4` with unit `X` without decimal places

#### Scenario: Fractional aggregated value rounds to whole integer on readout
- **WHEN** a dynamic stat such as `PM_STAT_AVG` produces a fractional multiplier value (for example `2.6`) during a transition
- **THEN** the overlay readout rounds the displayed value to the nearest whole integer (`3`) with unit `X`

#### Scenario: Metric remains graphable as a numeric series
- **WHEN** a user selects `MFG` in the Capture Application overlay UI
- **THEN** the metric is treated as numeric and can be added to both readout widgets and graph widgets
