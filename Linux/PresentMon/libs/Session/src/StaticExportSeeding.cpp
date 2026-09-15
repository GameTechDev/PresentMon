// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StaticExportSeeding.h"

#include <Measurement/StreamCatalog.h>

#include <unordered_map>

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;

namespace {
[[nodiscard]] bool IsWorkloadBoundStatic_(const SessionLoadout::FrameExportColumn& column)
{
	return column.streamBinding == msr::StreamBindingRequirement::WorkloadPid ||
		   column.streamBinding == msr::StreamBindingRequirement::Both;
}
} // namespace

void RefreshStaticExportSeeds(CaptureSessionWorkload& workload, CaptureSessionSegment& segment,
							  const bool workloadBoundOnly)
{
	if (!workload.WorkloadSubscriptionsActive()) {
		return;
	}
	std::unordered_map<msr::StreamId, msr::StreamPayload> seeds;
	for (const SessionLoadout::FrameExportColumn& column : workload.FrameExportColumns()) {
		if (column.leaf.delivery != msr::StreamDelivery::Static || !column.leaf.streamId) {
			continue;
		}
		if (workloadBoundOnly && !IsWorkloadBoundStatic_(column)) {
			continue;
		}
		if (const std::optional<msr::StreamPayload> value =
				workload.QueryStaticStream(column.leaf.catalogId, column.logicalDeviceId)) {
			seeds[*column.leaf.streamId] = *value;
		}
	}
	segment.MergeStaticExportSeeds(seeds);
}
} // namespace pmon::lin::ses
