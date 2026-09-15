// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StreamRegistry.h"
#include "Measurement/StreamCatalog.h"
#include "StreamResolveKey.h"

#include <cstddef>
#include <span>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pmon::lin::msr {
namespace {
/// True when \p key matches \p entry per stream binding requirement rules.
[[nodiscard]] bool ResolveKeyMatchesEntry(const StreamResolveKey& key, const ResolvedStreamEntry& entry)
{
	if (key.catalogId != entry.catalogId) {
		return false;
	}
	switch (entry.streamBinding) {
	case StreamBindingRequirement::None:
		return true;
	case StreamBindingRequirement::WorkloadPid:
		return true;
	case StreamBindingRequirement::LogicalDeviceId:
		if (!key.logicalDeviceId || !entry.logicalDeviceId) {
			return false;
		}
		return *key.logicalDeviceId == *entry.logicalDeviceId;
	case StreamBindingRequirement::Both:
		if (!key.logicalDeviceId || !entry.logicalDeviceId) {
			return false;
		}
		return *key.logicalDeviceId == *entry.logicalDeviceId;
	}
	return false;
}
} // namespace

void StreamRegistry::Clear()
{
	entries_.clear();
	byStreamId_.clear();
	upstreamByCatalogId_.clear();
}

void StreamRegistry::AddResolved(ResolvedStreamEntry entry)
{
	const std::size_t index = entries_.size();
	entries_.push_back(std::move(entry));
	byStreamId_[entries_.back().streamId] = index;
}

void StreamRegistry::IndexCatalogUpstreamDependencies(const std::string_view derivedCatalogId,
													  const std::span<const std::string> inputCatalogIds)
{
	if (inputCatalogIds.empty()) {
		return;
	}
	const std::string key(derivedCatalogId);
	const auto it = upstreamByCatalogId_.find(key);
	if (it == upstreamByCatalogId_.end()) {
		upstreamByCatalogId_.emplace(key, std::vector<std::string>(inputCatalogIds.begin(), inputCatalogIds.end()));
		return;
	}
	if (it->second.size() != inputCatalogIds.size() ||
		!std::equal(it->second.begin(), it->second.end(), inputCatalogIds.begin())) {
		spdlog::error("stream registry: inconsistent upstream ids for derived output {}", derivedCatalogId);
	}
}

std::span<const std::string> StreamRegistry::UpstreamCatalogIds(const std::string_view catalogId) const
{
	const auto it = upstreamByCatalogId_.find(std::string(catalogId));
	if (it == upstreamByCatalogId_.end()) {
		return {};
	}
	return it->second;
}

std::optional<StreamId> StreamRegistry::FindStreamId(const StreamResolveKey& key) const
{
	for (const auto& entry : entries_) {
		if (ResolveKeyMatchesEntry(key, entry)) {
			return entry.streamId;
		}
	}
	return std::nullopt;
}

std::optional<ResolvedStreamEntry> StreamRegistry::FindByStreamId(const StreamId streamId) const
{
	const auto it = byStreamId_.find(streamId);
	if (it == byStreamId_.end()) {
		return std::nullopt;
	}
	return entries_[it->second];
}

std::optional<StreamDelivery> StreamRegistry::DeliveryForCatalogId(const std::string_view catalogId) const
{
	for (const auto& entry : entries_) {
		if (entry.catalogId == catalogId) {
			return entry.delivery;
		}
	}
	return std::nullopt;
}

bool StreamRegistry::HasResolvedCatalog(const std::optional<LogicalDeviceId> scope,
										const std::string_view catalogId) const
{
	for (const ResolvedStreamEntry& entry : entries_) {
		if (entry.catalogId != catalogId) {
			continue;
		}
		if (scope) {
			if (entry.logicalDeviceId && *entry.logicalDeviceId == *scope) {
				return true;
			}
		} else if (!entry.logicalDeviceId) {
			return true;
		}
	}
	return false;
}

void StreamRegistry::RemoveResolved(const StreamId streamId)
{
	const auto it = byStreamId_.find(streamId);
	if (it == byStreamId_.end()) {
		return;
	}
	const std::size_t index = it->second;
	entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
	byStreamId_.clear();
	for (std::size_t i = 0; i < entries_.size(); ++i) {
		byStreamId_[entries_[i].streamId] = i;
	}
}
} // namespace pmon::lin::msr
