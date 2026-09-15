// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/SessionActivation.h>

#include "Measurement/IEventSink.h"
#include "Measurement/StreamCatalog.h"
#include "Measurement/StreamCoordinator.h"
#include <Measurement/StreamPollSchedule.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Session/SessionLoadout.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;

namespace {
[[nodiscard]] bool IsPresentStreamLeaf_(const msr::CatalogStreamEntry& leaf)
{
	return leaf.aggregationBinding.participation == msr::StreamAggregationParticipation::Frame;
}

[[nodiscard]] bool IncludeLeafInDefaultLoadout_(const msr::CatalogStreamEntry& leaf, const bool includePresent)
{
	if (leaf.visibility != msr::StreamVisibility::Public || leaf.delivery != msr::StreamDelivery::Event) {
		return false;
	}
	const bool workloadDeferred = leaf.streamBinding == msr::StreamBindingRequirement::WorkloadPid ||
								  leaf.streamBinding == msr::StreamBindingRequirement::Both;
	if (!leaf.streamId && !workloadDeferred) {
		return false;
	}
	if (!includePresent && IsPresentStreamLeaf_(leaf)) {
		return false;
	}
	return true;
}

[[nodiscard]] std::optional<uint64_t> DefaultPollPeriodForLeaf_(const msr::CatalogStreamEntry& leaf)
{
	return msr::ResolveLoadoutPollPeriodNs(leaf.pollSchedule);
}

void AppendLoadoutLeaf_(std::vector<SessionLoadout::Entry>& loadout, const msr::CatalogStreamEntry& leaf,
						const std::optional<msr::LogicalDeviceId> logicalDeviceId = std::nullopt)
{
	loadout.push_back(SessionLoadout::Entry{
		.catalogId = leaf.catalogId, .periodNs = DefaultPollPeriodForLeaf_(leaf), .logicalDeviceId = logicalDeviceId});
}
} // namespace

std::vector<SessionLoadout::Entry> DefaultSessionLoadout(const msr::StreamCatalog& catalog, const bool includePresent)
{
	std::vector<SessionLoadout::Entry> loadout;
	for (const msr::CatalogStreamEntry& leaf : catalog.global) {
		if (IncludeLeafInDefaultLoadout_(leaf, includePresent)) {
			AppendLoadoutLeaf_(loadout, leaf);
		}
	}
	for (const msr::DeviceStreamCatalog& section : catalog.devices) {
		for (const msr::CatalogStreamEntry& leaf : section.streams) {
			if (IncludeLeafInDefaultLoadout_(leaf, includePresent)) {
				AppendLoadoutLeaf_(loadout, leaf, section.device.id);
			}
		}
	}
	std::ranges::sort(loadout, [&catalog](const SessionLoadout::Entry& a, const SessionLoadout::Entry& b) {
		const auto ordinalFor = [&catalog](const std::string& id) -> int {
			for (const msr::CatalogStreamEntry& leaf : catalog.global) {
				if (leaf.catalogId == id) {
					return leaf.exportOrdinal;
				}
			}
			for (const msr::DeviceStreamCatalog& section : catalog.devices) {
				for (const msr::CatalogStreamEntry& leaf : section.streams) {
					if (leaf.catalogId == id) {
						return leaf.exportOrdinal;
					}
				}
			}
			return 0;
		};
		return ordinalFor(a.catalogId) < ordinalFor(b.catalogId);
	});
	return loadout;
}

namespace {
bool IsDeviceScopedInCatalog(const msr::StreamCatalog& catalog, const std::string_view catalogId)
{
	for (const msr::DeviceStreamCatalog& section : catalog.devices) {
		for (const msr::CatalogStreamEntry& leaf : section.streams) {
			if (leaf.catalogId == catalogId) {
				return true;
			}
		}
	}
	return false;
}

const msr::CatalogStreamEntry* FindLoadoutLeaf(const msr::StreamCatalog& catalog, const SessionLoadout::Entry& entry)
{
	if (entry.logicalDeviceId) {
		for (const msr::DeviceStreamCatalog& section : catalog.devices) {
			if (section.device.id != *entry.logicalDeviceId) {
				continue;
			}
			for (const msr::CatalogStreamEntry& leaf : section.streams) {
				if (leaf.catalogId == entry.catalogId) {
					return &leaf;
				}
			}
		}
		return nullptr;
	}
	for (const msr::CatalogStreamEntry& leaf : catalog.global) {
		if (leaf.catalogId == entry.catalogId) {
			return &leaf;
		}
	}
	for (const msr::DeviceStreamCatalog& section : catalog.devices) {
		for (const msr::CatalogStreamEntry& leaf : section.streams) {
			if (leaf.catalogId == entry.catalogId) {
				return &leaf;
			}
		}
	}
	return nullptr;
}

[[nodiscard]] std::optional<msr::LogicalDeviceId> LogicalDeviceIdForExportLeaf_(const msr::StreamCatalog& catalog,
																				const msr::CatalogStreamEntry& leaf)
{
	if (!leaf.streamId) {
		return std::nullopt;
	}
	for (const msr::DeviceStreamCatalog& section : catalog.devices) {
		for (const msr::CatalogStreamEntry& deviceLeaf : section.streams) {
			if (deviceLeaf.streamId == leaf.streamId) {
				return section.device.id;
			}
		}
	}
	return std::nullopt;
}

[[nodiscard]] std::string_view DeviceDisplayName_(const msr::StreamCatalog& catalog,
												  const msr::LogicalDeviceId deviceId)
{
	for (const msr::DeviceStreamCatalog& section : catalog.devices) {
		if (section.device.id == deviceId) {
			return section.device.name;
		}
	}
	return {};
}

void DisambiguateDuplicateCsvColumnNames_(const msr::StreamCatalog& catalog,
										  std::vector<msr::CatalogStreamEntry>& columns)
{
	std::unordered_map<std::string, std::size_t> nextSuffixIndex;
	for (msr::CatalogStreamEntry& leaf : columns) {
		const std::size_t occurrence = nextSuffixIndex[leaf.csvColumnName]++;
		if (occurrence == 0) {
			continue;
		}
		std::string suffix;
		if (const std::optional<msr::LogicalDeviceId> deviceId = LogicalDeviceIdForExportLeaf_(catalog, leaf)) {
			const std::string_view deviceName = DeviceDisplayName_(catalog, *deviceId);
			if (!deviceName.empty()) {
				suffix = std::string(deviceName);
			} else {
				suffix = "L" + std::to_string(deviceId->value);
			}
		} else if (leaf.streamId) {
			suffix = "S" + std::to_string(leaf.streamId->value);
		} else {
			suffix = leaf.catalogId;
		}
		leaf.csvColumnName = leaf.csvColumnName + "_" + suffix;
	}
}
} // namespace

namespace {
[[nodiscard]] bool StaticStreamHasExportValue_(const msr::StreamCoordinator& coordinator,
											   const msr::CatalogStreamEntry& leaf,
											   const std::optional<msr::LogicalDeviceId> queryScope)
{
	if (!leaf.streamId) {
		return false;
	}
	return coordinator.QueryStaticStream(leaf.catalogId, queryScope).has_value();
}
} // namespace

std::vector<SessionLoadout::FrameExportColumn> BuildFrameExportColumns(
	const msr::StreamCatalog& catalog, const std::span<const SessionLoadout::Entry> loadout,
	const std::optional<msr::LogicalDeviceId> sessionGpu, const msr::StreamCoordinator& coordinator,
	const bool allPublicColumns)
{
	std::vector<SessionLoadout::FrameExportColumn> columns;
	std::set<std::uint32_t> seenStreamIds;
	std::set<std::string> seenCatalogIdsWithoutStream;
	const auto tryAdd = [&](const msr::CatalogStreamEntry& leaf, const std::optional<msr::LogicalDeviceId> queryScope) {
		if (leaf.visibility != msr::StreamVisibility::Public || leaf.exportOrdinal <= 0) {
			return;
		}
		if (leaf.streamId) {
			if (!seenStreamIds.insert(leaf.streamId->value).second) {
				return;
			}
		} else {
			std::string dedupeKey = leaf.catalogId;
			if (queryScope) {
				dedupeKey += '\xff';
				dedupeKey += std::to_string(queryScope->value);
			}
			if (!seenCatalogIdsWithoutStream.insert(std::move(dedupeKey)).second) {
				return;
			}
		}
		msr::StreamBindingRequirement binding = msr::StreamBindingRequirement::None;
		if (leaf.streamId) {
			if (const std::optional<msr::StreamResolvedDescriptor> resolved =
					coordinator.DescribeStream(*leaf.streamId)) {
				binding = resolved->streamBinding;
			}
		}
		columns.push_back(
			SessionLoadout::FrameExportColumn{.leaf = leaf, .logicalDeviceId = queryScope, .streamBinding = binding});
	};
	if (allPublicColumns) {
		for (const msr::CatalogStreamEntry& leaf : catalog.global) {
			tryAdd(leaf, std::nullopt);
		}
		for (const msr::DeviceStreamCatalog& section : catalog.devices) {
			for (const msr::CatalogStreamEntry& leaf : section.streams) {
				tryAdd(leaf, section.device.id);
			}
		}
	} else {
		for (const msr::CatalogStreamEntry& leaf : catalog.global) {
			if (leaf.delivery != msr::StreamDelivery::Static) {
				continue;
			}
			if (!StaticStreamHasExportValue_(coordinator, leaf, std::nullopt)) {
				continue;
			}
			tryAdd(leaf, std::nullopt);
		}
		if (sessionGpu) {
			for (const msr::DeviceStreamCatalog& section : catalog.devices) {
				if (section.device.id != *sessionGpu) {
					continue;
				}
				for (const msr::CatalogStreamEntry& leaf : section.streams) {
					if (leaf.delivery != msr::StreamDelivery::Static) {
						continue;
					}
					if (!StaticStreamHasExportValue_(coordinator, leaf, sessionGpu)) {
						continue;
					}
					tryAdd(leaf, sessionGpu);
				}
			}
		}
		for (const SessionLoadout::Entry& entry : loadout) {
			if (const msr::CatalogStreamEntry* leaf = FindLoadoutLeaf(catalog, entry)) {
				tryAdd(*leaf, entry.logicalDeviceId);
			}
		}
	}
	std::vector<msr::CatalogStreamEntry> leaves;
	leaves.reserve(columns.size());
	for (const SessionLoadout::FrameExportColumn& column : columns) {
		leaves.push_back(column.leaf);
	}
	std::ranges::sort(leaves, [](const msr::CatalogStreamEntry& a, const msr::CatalogStreamEntry& b) {
		return a.exportOrdinal < b.exportOrdinal;
	});
	DisambiguateDuplicateCsvColumnNames_(catalog, leaves);
	for (std::size_t i = 0; i < columns.size(); ++i) {
		for (const msr::CatalogStreamEntry& disambiguated : leaves) {
			if (columns[i].leaf.streamId && disambiguated.streamId &&
				*columns[i].leaf.streamId == *disambiguated.streamId) {
				columns[i].leaf.csvColumnName = disambiguated.csvColumnName;
				break;
			}
			if (!columns[i].leaf.streamId && columns[i].leaf.catalogId == disambiguated.catalogId) {
				columns[i].leaf.csvColumnName = disambiguated.csvColumnName;
				break;
			}
		}
	}
	std::ranges::sort(columns,
					  [](const SessionLoadout::FrameExportColumn& a, const SessionLoadout::FrameExportColumn& b) {
						  return a.leaf.exportOrdinal < b.leaf.exportOrdinal;
					  });
	return columns;
}

std::optional<msr::LogicalDeviceId> PickSessionGpu(const std::span<const SessionLoadout::Entry> templateLoadout,
												   const msr::StreamCatalog& catalog)
{
	std::map<std::uint32_t, std::size_t> scoreByDeviceId;
	for (const SessionLoadout::Entry& entry : templateLoadout) {
		if (!IsDeviceScopedInCatalog(catalog, entry.catalogId)) {
			continue;
		}
		for (const msr::DeviceStreamCatalog& section : catalog.devices) {
			for (const msr::CatalogStreamEntry& leaf : section.streams) {
				if (leaf.catalogId != entry.catalogId || leaf.delivery != msr::StreamDelivery::Event) {
					continue;
				}
				++scoreByDeviceId[section.device.id.value];
			}
		}
	}
	if (scoreByDeviceId.empty()) {
		return std::nullopt;
	}
	const auto best =
		std::max_element(scoreByDeviceId.begin(), scoreByDeviceId.end(), [](const auto& a, const auto& b) {
			return a.second != b.second ? a.second < b.second : a.first > b.first;
		});
	return msr::LogicalDeviceId{best->first};
}

std::vector<SessionLoadout::Entry> ApplySessionGpuToLoadout(
	const std::span<const SessionLoadout::Entry> templateLoadout, const msr::StreamCatalog& catalog,
	const std::optional<msr::LogicalDeviceId> sessionGpu)
{
	std::vector<SessionLoadout::Entry> loadout;
	loadout.reserve(templateLoadout.size());
	for (const SessionLoadout::Entry& entry : templateLoadout) {
		SessionLoadout::Entry scoped = entry;
		if (sessionGpu && IsDeviceScopedInCatalog(catalog, entry.catalogId)) {
			scoped.logicalDeviceId = sessionGpu;
		}
		loadout.push_back(std::move(scoped));
	}
	return loadout;
}

void AppendSubscriptionsFromLoadout(msr::StreamCoordinator& coordinator, msr::IEventSink& sink,
									const std::span<const SessionLoadout::Entry> loadout,
									const msr::StreamCatalog& catalog,
									std::unordered_map<std::uint32_t, std::string>& streamIdToCatalogId)
{
	std::vector<msr::StreamSubscribeRequest> requests;
	requests.reserve(loadout.size());
	for (const SessionLoadout::Entry& entry : loadout) {
		const msr::CatalogStreamEntry* leaf = FindLoadoutLeaf(catalog, entry);
		if (leaf == nullptr || !leaf->streamId || leaf->delivery != msr::StreamDelivery::Event) {
			continue;
		}
		streamIdToCatalogId.emplace(leaf->streamId->value, std::string(entry.catalogId));
		requests.push_back(
			{.catalogId = entry.catalogId, .logicalDeviceId = entry.logicalDeviceId, .pollPeriodNs = entry.periodNs});
	}
	coordinator.SubscribeToStreams(requests, sink);
}

void AppendPresentCorrelationSubscriptions(msr::StreamCoordinator& coordinator, msr::IEventSink& sink,
										   const msr::StreamCatalog& catalog,
										   std::unordered_map<std::uint32_t, std::string>& streamIdToCatalogId)
{
	static constexpr const char* kCorrelationCatalogIds[] = {"#present_start_ms"};
	std::vector<SessionLoadout::Entry> correlationLoadout;
	for (const char* correlationId : kCorrelationCatalogIds) {
		correlationLoadout.push_back(SessionLoadout::Entry{
			.catalogId = correlationId, .periodNs = std::nullopt, .logicalDeviceId = std::nullopt});
	}
	AppendSubscriptionsFromLoadout(coordinator, sink, correlationLoadout, catalog, streamIdToCatalogId);
}
} // namespace pmon::lin::ses
