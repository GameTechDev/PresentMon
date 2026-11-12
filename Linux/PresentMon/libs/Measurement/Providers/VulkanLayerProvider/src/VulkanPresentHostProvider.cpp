// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanPresentHostProvider.h"

#include "IStreamProvider.h"
#include "Measurement/StreamEvent.h"
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamAggregationBinding.h>
#include "StreamPollPresets.h"
#include "StreamEventIds.h"
#include "ProviderFactoryRegistry.h"
#include "StreamFormatPresets.h"

#include <cstdint>
#include <memory>
#include <optional>

#include <string_view>
#include <vector>

namespace pmon::lin::msr::vulkan {
VulkanPresentHostProvider::VulkanPresentHostProvider() = default;

VulkanPresentHostProvider::~VulkanPresentHostProvider() = default;

std::string_view VulkanPresentHostProvider::ProviderNamespace() const { return "pmon_vulkan_present"; }

std::vector<ProviderDeviceCatalog> VulkanPresentHostProvider::DiscoverStreamsByDevice(WorkloadPid)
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
		 .valueFormat = ::pmon::lin::pcom::fmt::kMillisecondsFloat,
		 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssentialAnchor},
		{.catalogId = "#present_end_ms",
		 .csvColumnName = "PresentEndMs",
		 .visibility = StreamVisibility::Private,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = ::pmon::lin::pcom::fmt::kMillisecondsFloat,
		 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssential},
		{.catalogId = "#time_in_present_ms",
		 .csvColumnName = "TimeInPresentMs",
		 .exportOrdinal = 1100,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = ::pmon::lin::pcom::fmt::kMillisecondsFloat,
		 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssentialSegmentSample},
		{.catalogId = "#swapchain_handle",
		 .csvColumnName = "SwapChainAddress",
		 .exportOrdinal = 100,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Event,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = ::pmon::lin::pcom::fmt::kHexHandle,
		 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
		 .aggregationBinding = aggb::kFrameEssential},
		{.catalogId = "#workload_pid",
		 .csvColumnName = "ProcessID",
		 .exportOrdinal = 200,
		 .priority = 100,
		 .streamBinding = StreamBindingRequirement::WorkloadPid,
		 .delivery = StreamDelivery::Static,
		 .inputCatalogIds = {},
		 .available = true,
		 .valueFormat = ::pmon::lin::pcom::fmt::kOpaqueIdInteger,
		 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
	};
	return {device};
}

std::optional<StreamPayload> VulkanPresentHostProvider::QueryStaticStream(const ResolvedStreamBinding& binding,
																		  WorkloadPid)
{
	if (binding.catalogId != "#workload_pid") {
		return std::nullopt;
	}
	if (captureHost_ != nullptr) {
		if (const auto pid = captureHost_->LockedPresenterPid()) {
			return static_cast<std::int32_t>(*pid);
		}
	}
	return std::nullopt;
}

void VulkanPresentHostProvider::BindCaptureHost(vkp::VulkanCaptureHost* captureHost)
{
	captureHost_ = captureHost;
	if (captureHost_ == nullptr) {
		return;
	}
	captureHost_->SetIngestHandler([this](const vkp::VulkanCaptureIpcMessage& message) { IngestPresent_(message); });
}

void VulkanPresentHostProvider::IngestPresent_(const vkp::VulkanCaptureIpcMessage& message)
{
	const double presentStartMs = static_cast<double>(message.presentStartNs) / 1e6;
	const double presentEndMs = static_cast<double>(message.presentEndNs) / 1e6;
	const auto* startBinding = FindBinding("#present_start_ms", std::nullopt);
	const auto* timeInPresentBinding = FindBinding("#time_in_present_ms", std::nullopt);
	const auto* swapchainBinding = FindBinding("#swapchain_handle", std::nullopt);
	const TimestampNs timestampNs{presentEndMs > 0.0 ? static_cast<uint64_t>(presentEndMs * 1e6)
													 : static_cast<uint64_t>(presentStartMs * 1e6)};
	const GroupId frameGroup = AllocateGroupId();
	const ActivityId presentActivity = AllocateActivityId();
	// Emit swapchain before present_start so derived interval metrics can key by chain in the same group.
	if (swapchainBinding != nullptr) {
		EmitMeasurement(swapchainBinding->streamId, timestampNs, std::uint64_t{message.swapchainHandle}, frameGroup);
	}
	if (startBinding != nullptr) {
		EmitMeasurement(startBinding->streamId, timestampNs, presentStartMs, frameGroup, presentActivity);
	}
	if (timeInPresentBinding != nullptr && presentEndMs > presentStartMs) {
		const double timeInPresentMs = presentEndMs - presentStartMs;
		EmitMeasurement(timeInPresentBinding->streamId, timestampNs, timeInPresentMs, frameGroup, presentActivity);
	}
}

namespace {
const bool kRegisterVulkanPresentProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		100, [](msr::PollScheduler&) { return std::make_unique<VulkanPresentHostProvider>(); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::vulkan
