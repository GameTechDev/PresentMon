// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/Metrics.h>

#include <array>

namespace pmon::lin::ui {
namespace {
/// Metric catalog in MetricId order.
constexpr std::array<MetricInfo, kMetricCount> kMetrics_{{
	{.id = MetricId::FrameTime, .token = "frame_time", .label = "Frame time", .units = "ms", .precision = 2},
	{.id = MetricId::Fps, .token = "fps", .label = "FPS", .units = "fps", .precision = 1},
	{.id = MetricId::GpuUtil, .token = "gpu_util", .label = "GPU", .units = "%", .precision = 0},
	{.id = MetricId::GpuTemp, .token = "gpu_temp", .label = "GPU temp", .units = "C", .precision = 0},
	{.id = MetricId::CpuUtil, .token = "cpu_util", .label = "CPU", .units = "%", .precision = 0},
	{.id = MetricId::CpuTemp, .token = "cpu_temp", .label = "CPU temp", .units = "C", .precision = 0},
}};
static_assert(
	[] {
		for (std::size_t i = 0; i < kMetricCount; ++i) {
			if ((std::size_t)kMetrics_[i].id != i) {
				return false;
			}
		}
		return true;
	}(),
	"kMetrics_ must list every metric in MetricId order");
} // namespace

const MetricInfo& DescribeMetric(const MetricId metric) { return kMetrics_[(std::size_t)metric]; }

std::optional<MetricId> ParseMetric(const std::string& token)
{
	for (const MetricInfo& info : kMetrics_) {
		if (token == info.token) {
			return info.id;
		}
	}
	return std::nullopt;
}
} // namespace pmon::lin::ui
