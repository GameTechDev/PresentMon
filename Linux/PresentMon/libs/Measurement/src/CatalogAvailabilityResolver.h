// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include "StreamRegistry.h"
#include <Measurement/StreamPollSchedule.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamValueFormat.h>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pmon::lin::msr {
/// Coordinator resolve proposal (primary or derived) before or during winner selection.
struct ResolveCandidate
{
	IStreamProvider* provider = nullptr;
	std::string catalogId;
	std::string csvColumnName;
	int exportOrdinal = 0;
	StreamVisibility visibility = StreamVisibility::Public;
	std::optional<LogicalDeviceId> logicalDeviceId;
	std::optional<ProviderDeviceId> providerDeviceId;
	int priority = 0;
	StreamBindingRequirement streamBinding = StreamBindingRequirement::None;
	StreamDelivery delivery = StreamDelivery::Event;
	std::vector<std::string> inputCatalogIds;
	std::size_t providerIndex = 0;
	StreamValueFormat valueFormat{};
	StreamPollSchedule pollSchedule{};
	StreamAggregationBinding aggregationBinding = aggb::kSegmentDefault;
};

/// Keeps derived catalog proposals whose upstream inputs are satisfiable from the resolved primary registry.
[[nodiscard]] std::vector<ResolveCandidate> FilterAvailableDerivedCandidates(
	const StreamRegistry& primaryRegistry, std::span<const ResolveCandidate> derivedProposals);
} // namespace pmon::lin::msr
