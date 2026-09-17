// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DerivedStreamProviderBase.h"

#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "StreamCoordinatorImpl.h"
#include "StreamRegistry.h"
#include "StreamResolveKey.h"
#include <Measurement/StreamCatalog.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include "StreamEventIds.h"

namespace pmon::lin::msr {
std::size_t DerivedStreamProviderBase::StaticCacheKeyHash_::operator()(const StaticCacheKey_& key) const
{
	std::size_t h = std::hash<std::string>{}(key.catalogId);
	if (key.logicalDeviceId) {
		h ^= std::hash<std::uint32_t>{}(key.logicalDeviceId->value) + 0x9e3779b9 + (h << 6) + (h >> 2);
	}
	return h;
}

DerivedStreamProviderBase::DerivedStreamProviderBase(const StreamRegistry& registry, StreamCoordinatorImpl& coordinator)
	: registry_(registry)
	, coordinator_(coordinator)
{}

void DerivedStreamProviderBase::ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink,
													  const WorkloadPid workloadPid,
													  const std::optional<uint64_t> pollPeriodNs)
{
	(void)workloadPid;
	(void)pollPeriodNs;
	if (outboundSink_ == nullptr) {
		outboundSink_ = &sink;
	}
	bindings_.push_back(binding);
	RebuildInputStreamIds_();
	RefreshStaticUpstreamCache_();
}

void DerivedStreamProviderBase::DeactivateAllBindings()
{
	outboundSink_ = nullptr;
	bindings_.clear();
	upstreamStreamIds_.clear();
	staticUpstreamCache_.clear();
}

void DerivedStreamProviderBase::OnEvent(const StreamEvent& event)
{
	const std::lock_guard lock(upstreamEventMutex_);
	if (!upstreamStreamIds_.contains(event.streamId)) {
		return;
	}
	OnUpstreamStreamEvent(event);
}

void DerivedStreamProviderBase::EmitDerivedMeasurement(const StreamId streamId, const TimestampNs timestampNs,
													   StreamPayload value, const GroupId groupId)
{
	if (outboundSink_ == nullptr) {
		return;
	}
	outboundSink_->OnEvent(StreamEvent{.eventId = AllocateStreamEventId(),
									   .groupId = groupId,
									   .activityId = ActivityId{},
									   .streamId = streamId,
									   .timestampNs = timestampNs,
									   .value = std::move(value)});
}

std::optional<double> DerivedStreamProviderBase::CachedStaticDouble(
	const std::string_view catalogId, const std::optional<LogicalDeviceId> logicalDeviceId) const
{
	const StaticCacheKey_ key{.catalogId = std::string(catalogId), .logicalDeviceId = logicalDeviceId};
	const auto it = staticUpstreamCache_.find(key);
	if (it == staticUpstreamCache_.end()) {
		return std::nullopt;
	}
	return StreamPayloadAsDouble(it->second);
}

void DerivedStreamProviderBase::RebuildInputStreamIds_()
{
	upstreamStreamIds_.clear();
	for (const auto& outputBinding : bindings_) {
		const auto outputEntry = registry_.FindByStreamId(outputBinding.streamId);
		if (!outputEntry) {
			continue;
		}
		for (const std::string& inputId : registry_.UpstreamCatalogIds(outputEntry->catalogId)) {
			if (registry_.DeliveryForCatalogId(inputId) == StreamDelivery::Static) {
				continue;
			}
			StreamResolveKey key{.catalogId = inputId, .logicalDeviceId = std::nullopt};
			if (outputBinding.logicalDeviceId) {
				key.logicalDeviceId = outputBinding.logicalDeviceId;
			}
			if (const auto inputStreamId = registry_.FindStreamId(key)) {
				upstreamStreamIds_.insert(*inputStreamId);
			}
		}
	}
}

void DerivedStreamProviderBase::RefreshStaticUpstreamCache_()
{
	staticUpstreamCache_.clear();
	for (const auto& outputBinding : bindings_) {
		const auto outputEntry = registry_.FindByStreamId(outputBinding.streamId);
		if (!outputEntry) {
			continue;
		}
		const std::optional<LogicalDeviceId> logicalDeviceId = outputBinding.logicalDeviceId;
		// Static upstream inputs are queried once at activate; event inputs use upstreamStreamIds_.
		for (const std::string& inputId : registry_.UpstreamCatalogIds(outputEntry->catalogId)) {
			if (registry_.DeliveryForCatalogId(inputId) != StreamDelivery::Static) {
				continue;
			}
			const auto value = coordinator_.QueryStaticStream(inputId, logicalDeviceId);
			if (!value) {
				continue;
			}
			staticUpstreamCache_.insert_or_assign(
				StaticCacheKey_{.catalogId = inputId, .logicalDeviceId = logicalDeviceId}, *value);
		}
	}
}
} // namespace pmon::lin::msr
