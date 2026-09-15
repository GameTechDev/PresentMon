// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DerivedStreamProviderBase.h"
#include "IStreamProvider.h"
#include "StreamCoordinatorImpl.h"
#include <Measurement/StreamCatalog.h>
#include "StreamFormatPresets.h"
#include "StreamPollPresets.h"
#include <Measurement/StreamValueFormat.h>
#include "StreamResolveKey.h"
#include "StreamRegistry.h"
#include "ProviderFactoryRegistry.h"
#include <Measurement/StreamEvent.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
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
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven},
			{.catalogId = "#present_session_time_ms",
			 .csvColumnName = "TimeInMs",
			 .exportOrdinal = 800,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms"},
			 .available = false,
			 .valueFormat = {.kind = ValueKind::Float,
							 .places = 3,
							 .unit = PhysicalUnit::Second,
							 .exportScale = {.prefix = ScalePrefix::Milli},
							 .displayScale = {.prefix = ScalePrefix::Milli},
							 .sessionRelativeTime = true},
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven},
			{.catalogId = "#presented_frame_time",
			 .csvColumnName = "PresentedFrameTimeMs",
			 .exportOrdinal = 900,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms"},
			 .available = false,
			 .valueFormat = ::pmon::lin::pcom::fmt::kMillisecondsFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven},
			{.catalogId = "#present_instant_fps",
			 .csvColumnName = "PresentInstantFps",
			 .exportOrdinal = 1000,
			 .priority = 50,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {"#present_start_ms"},
			 .available = false,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFramesPerSecondFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kEventDriven},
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
		const std::optional<double> scalar = StreamPayloadAsDouble(event.value);
		if (!scalar) {
			return;
		}
		lastValueByStreamId_[event.streamId] = *scalar;

		const auto entry = Registry().FindByStreamId(event.streamId);
		if (!entry) {
			return;
		}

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
	void EmitPresentStartDerived_(const TimestampNs timestampNs, const double presentStartMs, const GroupId groupId)
	{
		std::optional<double> deltaMs;
		if (lastPresentStartMs_.has_value() && presentStartMs > *lastPresentStartMs_) {
			deltaMs = presentStartMs - *lastPresentStartMs_;
		}
		for (const auto& outputBinding : ActiveBindings()) {
			if (outputBinding.catalogId == "#present_frame_index") {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, static_cast<double>(nextFrameIndex_++),
									   groupId);
			} else if (outputBinding.catalogId == "#present_session_time_ms") {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, presentStartMs, groupId);
			} else if (outputBinding.catalogId == "#presented_frame_time") {
				const double between = deltaMs.has_value() ? *deltaMs : 0.0;
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, between, groupId);
			} else if (outputBinding.catalogId == "#present_instant_fps" && deltaMs.has_value() && *deltaMs > 0.0) {
				EmitDerivedMeasurement(outputBinding.streamId, timestampNs, 1000.0 / *deltaMs, groupId);
			}
		}
		lastPresentStartMs_ = presentStartMs;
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
	std::optional<double> lastPresentStartMs_;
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
