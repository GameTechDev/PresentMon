// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::ui {
/// Metrics a UI can bind; series bind by token.
enum class MetricId : uint8_t
{
	FrameTime,
	Fps,
	GpuUtil,
	GpuTemp,
	CpuUtil,
	CpuTemp,
};

/// Number of MetricId values.
inline constexpr std::size_t kMetricCount = 6;

/// Static description of one metric.
struct MetricInfo
{
	/// Metric identity.
	MetricId id;
	/// Stable token (inspection, control arguments).
	const char* token;
	/// Human-readable label.
	const char* label;
	/// Display units.
	const char* units;
	/// Decimals shown in readouts.
	int precision;
};

/// Description of `metric`.
[[nodiscard]] const MetricInfo& DescribeMetric(MetricId metric);
/// Metric whose token is `token`; empty for unknown tokens.
[[nodiscard]] std::optional<MetricId> ParseMetric(const std::string& token);
} // namespace pmon::lin::ui
