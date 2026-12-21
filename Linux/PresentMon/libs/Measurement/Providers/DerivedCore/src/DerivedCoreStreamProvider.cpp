// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DerivedStreamProviderBase.h"
#include "IStreamProvider.h"
#include "StreamCoordinatorImpl.h"
#include <Measurement/StreamCatalog.h>
#include "StreamFormatPresets.h"
#include "StreamPollPresets.h"
#include "StreamResolveKey.h"
#include "StreamRegistry.h"
#include "ProviderFactoryRegistry.h"
#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace pmon::lin::msr::derived_core {
namespace {
[[nodiscard]] std::optional<StreamId> ResolveUpstreamStreamId_(const StreamRegistry& registry,
															   const ResolvedStreamBinding& outputBinding,
															   const std::string_view inputId)
{
	StreamResolveKey key{.catalogId = std::string(inputId), .logicalDeviceId = std::nullopt};
	if (outputBinding.logicalDeviceId) {
		key.logicalDeviceId = outputBinding.logicalDeviceId;
	}
	return registry.FindStreamId(key);
}

[[nodiscard]] std::optional<std::uint64_t> PayloadAsU64_(const StreamPayload& payload)
{
	if (const auto* asU64 = std::get_if<std::uint64_t>(&payload)) {
		return *asU64;
	}
	if (const auto* asU32 = std::get_if<std::uint32_t>(&payload)) {
		return static_cast<std::uint64_t>(*asU32);
	}
	if (const auto scalar = StreamPayloadAsDouble(payload)) {
		if (*scalar >= 0.0) {
			return static_cast<std::uint64_t>(*scalar);
		}
	}
	return std::nullopt;
}
} // namespace

/// Vendor-neutral derived metrics from primary measurement streams.
class DerivedCoreStreamProvider final : public DerivedStreamProviderBase
{
public:
	DerivedCoreStreamProvider(const StreamRegistry& registry, StreamCoordinatorImpl& coordinator)
		: DerivedStreamProviderBase(registry, coordinator)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "pmon_derived_core"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override
	{
		std::vector<ProviderDeviceCatalog> catalogs;
		ProviderDeviceCatalog present{};
		present.streams = {
			{.catalogId = "#present_frame_index",
			 .csvColumnName = "FrameIndex",
			 .exportOrdinal = 700,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms"},
			 .available = false,
			 .valueFormat = ::pmon::lin::pcom::fmt::kCountInteger,
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
			 .aggregationBinding = aggb::kFrameOptionalSegmentSample},
			{.catalogId = "#present_session_time_ms",
			 .csvColumnName = "TimeInSeconds",
			 .exportOrdinal = 800,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms"},
			 .available = false,
			 .valueFormat = ::pmon::lin::pcom::fmt::kSessionRelativeSecondsFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
			 .aggregationBinding = aggb::kFrameOptionalSegmentSample},
			{.catalogId = "#presented_frame_time",
			 .csvColumnName = "msBetweenPresents",
			 .exportOrdinal = 900,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms", "#swapchain_handle"},
			 .available = false,
			 .valueFormat = ::pmon::lin::pcom::fmt::kMillisecondsFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
			 .aggregationBinding = aggb::kFrameOptionalSegmentSample},
			{.catalogId = "#present_instant_fps",
			 .csvColumnName = "PresentInstantFps",
			 .exportOrdinal = 1000,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms", "#swapchain_handle"},
			 .available = false,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFramesPerSecondFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven,
			 .aggregationBinding = aggb::kFrameOptionalSegmentSample},
		};
		catalogs.push_back(std::move(present));

		ProviderDeviceId nextDeviceId{1};
		for (const auto& [fingerprint, logicalDeviceId] : Coordinator().LogicalDeviceAssignments()) {
			ProviderDeviceCatalog gpu{};
			gpu.deviceId = nextDeviceId;
			nextDeviceId = ProviderDeviceId{nextDeviceId.value + 1};
			gpu.fingerprint = fingerprint;
			gpu.streams = {
				{.catalogId = "#gpu_core_clock_load_percent",
				 .csvColumnName = "GPUCoreClockLoadPercent",
				 .exportOrdinal = 2800,
				 .priority = 50,
				 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
				 .delivery = StreamDelivery::Event,
				 .inputCatalogIds = {"#gpu_core_clock_mhz", "#gpu_core_clock_max_mhz"},
				 .available = false,
				 .valueFormat = ::pmon::lin::pcom::fmt::kPercentFloat,
				 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven},
				{.catalogId = "#gpu_mem_clock_load_percent",
				 .csvColumnName = "GPUMemClockLoadPercent",
				 .exportOrdinal = 2900,
				 .priority = 50,
				 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
				 .delivery = StreamDelivery::Event,
				 .inputCatalogIds = {"#gpu_mem_clock_mhz", "#gpu_mem_clock_max_mhz"},
				 .available = false,
				 .valueFormat = ::pmon::lin::pcom::fmt::kPercentFloat,
				 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven},
			};
			(void)logicalDeviceId;
			catalogs.push_back(std::move(gpu));
		}
		return catalogs;
	}

	void OnUpstreamStreamEvent(const StreamEvent& event) override
	{
		const auto entry = Registry().FindByStreamId(event.streamId);
		if (!entry) {
			return;
		}

		if (entry->catalogId == "#swapchain_handle") {
			if (const std::optional<std::uint64_t> handle = PayloadAsU64_(event.value)) {
				swapchainByGroupId_[event.groupId.value] = *handle;
			}
			return;
		}

		const std::optional<double> scalar = StreamPayloadAsDouble(event.value);
		if (!scalar) {
			return;
		}
		lastValueByStreamId_[event.streamId] = *scalar;

		if (entry->catalogId == "#present_start_ms") {
			EmitPresentStartDerived_(event.timestampNs, *scalar, event.groupId);
			return;
		}
		if (entry->catalogId == "#gpu_core_clock_mhz") {
			for (const auto& outputBinding : ActiveBindings()) {
				TryEmitGpuCoreLoad_(outputBinding, event.timestampNs, event.groupId);
			}
		} else if (entry->catalogId == "#gpu_mem_clock_mhz") {
			for (const auto& outputBinding : ActiveBindings()) {
				TryEmitGpuMemLoad_(outputBinding, event.timestampNs, event.groupId);
			}
		}
	}
private:
	/// Emits frame-index / session time always; between-presents and instant FPS only when a prior
	/// present exists on the same swap chain (Windows omits inventing a first-frame interval).
	void EmitPresentStartDerived_(const TimestampNs timestampNs, const double presentStartMs, const GroupId groupId)
	{
		std::optional<std::uint64_t> swapchainHandle;
		const auto chainIt = swapchainByGroupId_.find(groupId.value);
		if (chainIt != swapchainByGroupId_.end()) {
			swapchainHandle = chainIt->second;
			swapchainByGroupId_.erase(chainIt);
		}

		std::optional<double> deltaMs;
		if (swapchainHandle) {
			const auto priorIt = lastPresentStartMsBySwapchain_.find(*swapchainHandle);
			if (priorIt != lastPresentStartMsBySwapchain_.end() && presentStartMs > priorIt->second) {
				deltaMs = presentStartMs - priorIt->second;
			}
		}

		for (const auto& outputBinding : ActiveBindings()) {
			if (outputBinding.catalogId == "#present_frame_index") {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, static_cast<double>(nextFrameIndex_++),
									   groupId);
			} else if (outputBinding.catalogId == "#present_session_time_ms") {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, presentStartMs, groupId);
			} else if (outputBinding.catalogId == "#presented_frame_time" && deltaMs.has_value()) {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, *deltaMs, groupId);
			} else if (outputBinding.catalogId == "#present_instant_fps" && deltaMs.has_value() && *deltaMs > 0.0) {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, 1000.0 / *deltaMs, groupId);
			}
		}

		if (swapchainHandle) {
			lastPresentStartMsBySwapchain_[*swapchainHandle] = presentStartMs;
		}
	}

	[[nodiscard]] std::optional<double> CachedValue_(const ResolvedStreamBinding& outputBinding,
													 const std::string_view inputId) const
	{
		const auto id = ResolveUpstreamStreamId_(Registry(), outputBinding, inputId);
		if (!id) {
			return std::nullopt;
		}
		const auto it = lastValueByStreamId_.find(*id);
		if (it == lastValueByStreamId_.end()) {
			return std::nullopt;
		}
		return it->second;
	}

	void TryEmitGpuCoreLoad_(const ResolvedStreamBinding& outputBinding, const TimestampNs timestampNs,
							 const GroupId groupId)
	{
		if (outputBinding.catalogId != "#gpu_core_clock_load_percent") {
			return;
		}
		const std::optional<LogicalDeviceId> logicalDeviceId = outputBinding.logicalDeviceId;
		const auto current = CachedValue_(outputBinding, "#gpu_core_clock_mhz");
		const auto maxClock = CachedStaticDouble("#gpu_core_clock_max_mhz", logicalDeviceId);
		if (!current || !maxClock || *maxClock <= 0.0) {
			return;
		}
		const double percent = (*current / *maxClock) * 100.0;
		EmitDerivedMeasurement(outputBinding.streamId, timestampNs, percent, groupId);
	}

	void TryEmitGpuMemLoad_(const ResolvedStreamBinding& outputBinding, const TimestampNs timestampNs,
							const GroupId groupId)
	{
		if (outputBinding.catalogId != "#gpu_mem_clock_load_percent") {
			return;
		}
		const std::optional<LogicalDeviceId> logicalDeviceId = outputBinding.logicalDeviceId;
		const auto current = CachedValue_(outputBinding, "#gpu_mem_clock_mhz");
		const auto maxClock = CachedStaticDouble("#gpu_mem_clock_max_mhz", logicalDeviceId);
		if (!current || !maxClock || *maxClock <= 0.0) {
			return;
		}
		const double percent = (*current / *maxClock) * 100.0;
		EmitDerivedMeasurement(outputBinding.streamId, timestampNs, percent, groupId);
	}

	std::unordered_map<StreamId, double, std::hash<StreamId>> lastValueByStreamId_;
	/// Swapchain handle for the current present group (filled when `#swapchain_handle` arrives first).
	std::unordered_map<std::uint32_t, std::uint64_t> swapchainByGroupId_;
	/// Last present-start time (ms) keyed by swapchain handle for between-presents intervals.
	std::unordered_map<std::uint64_t, double> lastPresentStartMsBySwapchain_;
	std::size_t nextFrameIndex_ = 0;
};

namespace {
const bool kRegisterDerivedCoreProvider = [] {
	msr::RegisterDerivedStreamProvider(
		50, [](msr::PollScheduler&, msr::StreamRegistry& registry, msr::StreamCoordinatorImpl& coordinator) {
			return std::make_unique<DerivedCoreStreamProvider>(registry, coordinator);
		});
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::derived_core
