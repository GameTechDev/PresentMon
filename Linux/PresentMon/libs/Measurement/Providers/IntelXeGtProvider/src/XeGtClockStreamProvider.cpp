// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DeviceFingerprint.h"
#include "IntelDrmRenderDiscover.h"
#include "IntelXeGtClockDiscover.h"
#include "Parse.h"
#include "PollScheduler.h"
#include "ReusableTextFile.h"
#include "StreamProviderBase.h"
#include <Measurement/StreamCatalog.h>
#include "ProviderFactoryRegistry.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::msr::intel_xe_gt_clock {
namespace {
using pmon::lin::pcom::DiscoverIntelRenderNodesForDriver;
using pmon::lin::pcom::DiscoverXeGtActFreqPathForRender;
using pmon::lin::pcom::ParseUint64Field;
using pmon::lin::pcom::ReusableTextFile;

[[nodiscard]] std::optional<double> FrequencyMhzFromRaw_(uint64_t raw)
{
	if (raw == 0) {
		return std::nullopt;
	}
	if (raw > 1'000'000) {
		return static_cast<double>(raw) / 1'000'000.0;
	}
	return static_cast<double>(raw);
}

class XeGtClockStreamProvider final : public StreamProviderBase
{
public:
	explicit XeGtClockStreamProvider(PollScheduler& pollScheduler)
		: StreamProviderBase(pollScheduler)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "intel_xe_gt_clock"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override
	{
		bindingsCache_.clear();
		std::vector<ProviderDeviceCatalog> devices;
		const auto nodes = DiscoverIntelRenderNodesForDriver("xe");
		ProviderDeviceId nextDeviceId{1};
		for (const auto& node : nodes) {
			const auto actFreq = DiscoverXeGtActFreqPathForRender(node.renderName);
			const bool coreClockOk = actFreq.has_value();
			ProviderDeviceCatalog device{};
			const ProviderDeviceId deviceId = nextDeviceId;
			nextDeviceId = ProviderDeviceId{nextDeviceId.value + 1};
			device.deviceId = deviceId;
			device.fingerprint = DeviceFingerprint::GraphicsAdapter(node.pciBdf);
			if (coreClockOk) {
				XeGtBinding binding{};
				binding.pciBdf = node.pciBdf;
				binding.actFreqPath = *actFreq;
				bindingsCache_[deviceId] = std::move(binding);
			}
			device.streams = {{.catalogId = "#gpu_core_clock_mhz",
							   .csvColumnName = "GPUFrequency",
							   .exportOrdinal = 1600,
							   .priority = 16,
							   .streamBinding = StreamBindingRequirement::LogicalDeviceId,
							   .delivery = StreamDelivery::Event,
							   .inputCatalogIds = {},
							   .available = coreClockOk,
							   .valueFormat = ::pmon::lin::pcom::fmt::kFrequencyMegaHertz,
							   .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry}};
			devices.push_back(std::move(device));
		}
		return devices;
	}

	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override
	{
		if (binding.providerDeviceId) {
			const auto it = bindingsCache_.find(*binding.providerDeviceId);
			if (it != bindingsCache_.end()) {
				auto& file = sysfsFiles_[it->second.actFreqPath];
				if (!file.IsOpen()) {
					(void)file.Open(it->second.actFreqPath);
				}
			}
		}
		StreamProviderBase::ActivateStreamBinding(binding, sink, workloadPid, pollPeriodNs);
	}

	void DeactivateAllBindings() override
	{
		for (auto& [path, file] : sysfsFiles_) {
			(void)path;
			file.Close();
		}
		sysfsFiles_.clear();
		StreamProviderBase::DeactivateAllBindings();
	}
private:
	struct XeGtBinding
	{
		std::string pciBdf;
		std::string actFreqPath;
	};

	void OnPollStream_(StreamId streamId, uint64_t nowNs) override
	{
		const auto* binding = FindBinding(streamId);
		if (binding == nullptr || !binding->providerDeviceId) {
			return;
		}
		const auto it = bindingsCache_.find(*binding->providerDeviceId);
		if (it == bindingsCache_.end()) {
			return;
		}
		auto& file = sysfsFiles_[it->second.actFreqPath];
		if (!file.IsOpen()) {
			return;
		}
		const auto line = file.ReadFirstLine();
		if (!line) {
			return;
		}
		const auto raw = ParseUint64Field(*line);
		if (!raw) {
			return;
		}
		if (const auto mhz = FrequencyMhzFromRaw_(*raw)) {
			EmitMeasurement(binding->streamId, TimestampNs{nowNs}, *mhz);
		}
	}

	std::map<ProviderDeviceId, XeGtBinding> bindingsCache_;
	std::map<std::string, ReusableTextFile> sysfsFiles_;
};
} // namespace

namespace {
const bool kRegisterXeGtClockProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler& pollScheduler) { return std::make_unique<XeGtClockStreamProvider>(pollScheduler); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_xe_gt_clock
