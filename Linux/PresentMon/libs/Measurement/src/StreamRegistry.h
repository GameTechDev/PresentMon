// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "StreamResolveKey.h"
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamValueFormat.h>
#include <Measurement/StreamPollSchedule.h>
#include <Measurement/StreamAggregationBinding.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pmon::lin::msr {
/// Immutable registry row after coordinator resolve (winner selection per catalog id + scope).
struct ResolvedStreamEntry
{
	/// Coordinator-assigned stream id.
	StreamId streamId{};
	/// Canonical catalog id.
	std::string catalogId;
	std::string csvColumnName;
	int exportOrdinal = 0;
	StreamVisibility visibility = StreamVisibility::Public;
	/// Logical GPU scope when bound; empty for device-less streams.
	std::optional<LogicalDeviceId> logicalDeviceId;
	/// Subscription lookup requirements for this row.
	StreamBindingRequirement streamBinding = StreamBindingRequirement::None;
	/// How consumers receive values for this catalog id.
	StreamDelivery delivery = StreamDelivery::Event;
	/// Upstream catalog ids when this row is derived.
	std::vector<std::string> inputCatalogIds;
	/// Winner priority at resolve (tie-break and derived replace).
	int priority = 0;
	StreamValueFormat valueFormat{};
	StreamPollSchedule pollSchedule{};
	StreamAggregationBinding aggregationBinding = aggb::kSegmentDefault;
};

/// Session-local table of resolved streams and derived upstream edges.
class StreamRegistry
{
public:
	/// Clears entries and indexes for a new resolve pass.
	void Clear();
	/// Appends a resolved row and indexes it by stream id.
	void AddResolved(ResolvedStreamEntry entry);
	/// Removes a resolved row and reindexes (resolve-time replace).
	void RemoveResolved(StreamId streamId);
	/// Records upstream catalog ids for a derived output (validates consistency on repeat).
	void IndexCatalogUpstreamDependencies(std::string_view derivedCatalogId,
										  std::span<const std::string> inputCatalogIds);
	/// Upstream catalog ids for a derived output; empty span when unknown or primary.
	[[nodiscard]] std::span<const std::string> UpstreamCatalogIds(std::string_view catalogId) const;
	[[nodiscard]] const std::vector<ResolvedStreamEntry>& Entries() const { return entries_; }
	/// Finds stream id matching resolve key rules for \p key.
	[[nodiscard]] std::optional<StreamId> FindStreamId(const StreamResolveKey& key) const;
	[[nodiscard]] std::optional<ResolvedStreamEntry> FindByStreamId(StreamId streamId) const;
	/// Returns delivery mode for the first registry row with matching catalog id (any scope).
	[[nodiscard]] std::optional<StreamDelivery> DeliveryForCatalogId(std::string_view catalogId) const;
	/// True when a resolved row exists for \p scope and \p catalogId (primary availability for derived filter).
	[[nodiscard]] bool HasResolvedCatalog(std::optional<LogicalDeviceId> scope, std::string_view catalogId) const;
private:
	/// Ordered resolved rows (stable indices for internal maps).
	std::vector<ResolvedStreamEntry> entries_;
	/// Stream id → index into `entries_`.
	std::unordered_map<StreamId, std::size_t, std::hash<StreamId>> byStreamId_;
	/// Derived output catalog id → upstream input catalog ids.
	std::unordered_map<std::string, std::vector<std::string>> upstreamByCatalogId_;
};
} // namespace pmon::lin::msr
