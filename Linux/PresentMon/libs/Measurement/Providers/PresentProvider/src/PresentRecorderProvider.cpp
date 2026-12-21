// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PresentRecorderProvider.h"

#include "IStreamProvider.h"
#include "ProviderFactoryRegistry.h"
#include "StreamEventIds.h"
#include "StreamFormatPresets.h"
#include "StreamPollPresets.h"
#include <InjectedFramework/FrameworkEnvironment.h>
#include <Measurement/FrameClaim.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

namespace pmon::lin::msr::present {
PresentRecorderProvider::PresentRecorderProvider() = default;

PresentRecorderProvider::~PresentRecorderProvider() = default;

std::string_view PresentRecorderProvider::ProviderNamespace() const { return "pmon_present"; }

std::vector<ProviderDeviceCatalog> PresentRecorderProvider::DiscoverStreamsByDevice(WorkloadPid)
{
	ProviderDeviceCatalog device{};
	device.streams = {
		{.catalogId = "#present_start_ms",
		 .csvColumnName = "PresentStartMs",
		 .visibility = StreamVisibility::Private,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = pcom::fmt::kMillisecondsFloat,
		 .pollSchedule = pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssentialAnchor},
		{.catalogId = "#present_end_ms",
		 .csvColumnName = "PresentEndMs",
		 .visibility = StreamVisibility::Private,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = pcom::fmt::kMillisecondsFloat,
		 .pollSchedule = pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssential},
		{.catalogId = "#time_in_present_ms",
		 .csvColumnName = "TimeInPresentMs",
		 .exportOrdinal = 1100,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = pcom::fmt::kMillisecondsFloat,
		 .pollSchedule = pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssentialSegmentSample},
		{.catalogId = "#swapchain_handle",
		 .csvColumnName = "SwapChainAddress",
		 .exportOrdinal = 100,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = pcom::fmt::kHexHandle,
		 .pollSchedule = pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssentialUInt64},
		{.catalogId = "#workload_pid",
		 .csvColumnName = "ProcessID",
		 .exportOrdinal = 200,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Static,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = pcom::fmt::kOpaqueIdInteger,
		 .pollSchedule = pcom::poll::kStatic},
	};
	return {device};
}

std::optional<StreamPayload> PresentRecorderProvider::QueryStaticStream(const ResolvedStreamBinding& binding,
																		WorkloadPid)
{
	if (binding.catalogId != "#workload_pid" || source_ == nullptr) {
		return std::nullopt;
	}
	if (const auto pid = source_->LockedPresenterPid()) {
		return (std::int32_t)*pid;
	}
	return std::nullopt;
}

void PresentRecorderProvider::BindSession(const ProviderServices& services)
{
	{
		const std::lock_guard lock(ingestMutex_);
		frameClaims_ = services.frameClaims;
	}
	BindPresentSource(services.presentSource);
}

void PresentRecorderProvider::UnbindSession()
{
	const std::lock_guard lock(ingestMutex_);
	frameClaims_ = nullptr;
}

void PresentRecorderProvider::BindPresentSource(IPresentSource* source)
{
	source_ = source;
	if (source_ == nullptr) {
		return;
	}
	source_->SetPresentHandler([this](const PresentSample& present) { IngestPresent_(present); });
}

std::unique_lock<std::mutex> PresentRecorderProvider::PauseIngest() { return std::unique_lock(ingestMutex_); }

void PresentRecorderProvider::IngestPresent_(const PresentSample& present)
{
	const std::lock_guard lock(ingestMutex_);
	const double presentStartMs = (double)present.startNs / 1e6;
	const double presentEndMs = (double)present.endNs / 1e6;
	const auto* startBinding = FindBinding("#present_start_ms", std::nullopt);
	const auto* endBinding = FindBinding("#present_end_ms", std::nullopt);
	const auto* timeInPresentBinding = FindBinding("#time_in_present_ms", std::nullopt);
	const auto* swapchainBinding = FindBinding("#swapchain_handle", std::nullopt);
	const TimestampNs timestampNs{presentEndMs > 0.0 ? (uint64_t)(presentEndMs * 1e6)
													 : (uint64_t)(presentStartMs * 1e6)};
	const GroupId frameGroup = AllocateGroupId();
	const ActivityId presentActivity = AllocateActivityId();
	// Emit swapchain before the claim and present_start so the group's chain is known before correlated providers
	// emit into it from their claim listener (their counts are dropped when the chain is not yet known), and so
	// derived interval metrics can key by chain in the same group.
	if (swapchainBinding != nullptr) {
		EmitMeasurement(swapchainBinding->streamId, timestampNs, std::uint64_t{present.swapchainHandle}, frameGroup);
	}
	// Announced before present_start: correlated providers emit into the group from their listener, and the essential
	// fields below may complete the group.
	if (frameClaims_ != nullptr) {
		frameClaims_->Publish(FrameClaim{
			.key = FrameKey{.pid = present.pid, .surfaceId = present.surfaceId, .serial = present.serial},
			.groupId = frameGroup,
			.timestampNs = timestampNs,
		});
	}
	if (startBinding != nullptr) {
		EmitMeasurement(startBinding->streamId, timestampNs, presentStartMs, frameGroup, presentActivity);
	}
	// A frame essential: without it the group waits for the hold timeout instead of completing with the frame.
	if (endBinding != nullptr) {
		EmitMeasurement(endBinding->streamId, timestampNs, presentEndMs, frameGroup, presentActivity);
	}
	if (timeInPresentBinding != nullptr && presentEndMs > presentStartMs) {
		EmitMeasurement(timeInPresentBinding->streamId, timestampNs, presentEndMs - presentStartMs, frameGroup,
						presentActivity);
	}
}

namespace {
const bool kRegisterPresentProvider = [] {
	// The present provider needs the injected present module in the child (its Frame-channel emitter).
	RegisterPrimaryStreamProvider(100, [](PollScheduler&) { return std::make_unique<PresentRecorderProvider>(); },
								  {ifr::kPresentModule});
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::present
