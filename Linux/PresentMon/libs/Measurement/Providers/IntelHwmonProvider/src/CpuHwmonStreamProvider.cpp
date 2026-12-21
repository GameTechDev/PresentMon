// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "PollScheduler.h"
#include <Measurement/StreamCatalog.h>
#include "StreamProviderBase.h"
#include "ProviderFactoryRegistry.h"

#include "PollSourceReadState.h"
#include "ReusableTextFile.h"
#include "Parse.h"

#include <cstdint>
#include <dirent.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::msr::intel_hwmon {
namespace {
using pmon::lin::pcom::NotePollSourceReadFailure;
using pmon::lin::pcom::NotePollSourceReadSuccess;
using pmon::lin::pcom::ParseUint64Field;
using pmon::lin::pcom::PollSourceReadState;
using pmon::lin::pcom::ReusableTextFile;

/// Finds coretemp hwmon temp1_input under /sys/class/hwmon.
[[nodiscard]] std::optional<std::string> DiscoverCoretempPath_()
{
	DIR* dir = opendir("/sys/class/hwmon");
	if (dir == nullptr) {
		return std::nullopt;
	}
	std::optional<std::string> tempPath;
	while (const dirent* entry = readdir(dir)) {
		if (entry->d_name[0] == '.') {
			continue;
		}
		const std::string hwmonPath = std::string("/sys/class/hwmon/") + entry->d_name;
		ReusableTextFile nameFile;
		if (!nameFile.Open(hwmonPath + "/name")) {
			continue;
		}
		const auto name = nameFile.ReadFirstLine();
		if (!name || *name != "coretemp") {
			continue;
		}
		tempPath = hwmonPath + "/temp1_input";
		break;
	}
	closedir(dir);
	return tempPath;
}

/// CPU package temperature from coretemp sysfs (device-less).
class CpuHwmonStreamProvider final : public StreamProviderBase
{
public:
	explicit CpuHwmonStreamProvider(PollScheduler& pollScheduler)
		: StreamProviderBase(pollScheduler)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "cpu_hwmon"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override
	{
		tempPath_.clear();
		if (const auto path = DiscoverCoretempPath_()) {
			tempPath_ = *path;
		}
		const bool tempAvailable = !tempPath_.empty();
		ProviderDeviceCatalog device{};
		device.fingerprint = std::nullopt;
		device.streams = {{.catalogId = "#cpu_temp_celsius",
						   .csvColumnName = "CPUTemperature",
						   .exportOrdinal = 2100,
						   .priority = 10,
						   .streamBinding = StreamBindingRequirement::None,
						   .delivery = StreamDelivery::Event,
						   .inputCatalogIds = {},
						   .available = tempAvailable,
						   .valueFormat = ::pmon::lin::pcom::fmt::kTempCelsius,
						   .pollSchedule = ::pmon::lin::pcom::poll::kPolledTemperature,
						   .aggregationBinding = aggb::kSegmentHold}};
		return {device};
	}

	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override
	{
		if (!tempPath_.empty()) {
			(void)tempFile_.Open(tempPath_);
		}
		StreamProviderBase::ActivateStreamBinding(binding, sink, workloadPid, pollPeriodNs);
	}

	void DeactivateAllBindings() override
	{
		tempFile_.Close();
		tempReadState_ = {};
		StreamProviderBase::DeactivateAllBindings();
	}
protected:
	[[nodiscard]] PollBootstrapKind PollBootstrapKindForBinding_(const ResolvedStreamBinding& binding) const override
	{
		if (binding.catalogId == "#cpu_temp_celsius") {
			return PollBootstrapKind::ImmediateSample;
		}
		return PollBootstrapKind::None;
	}
private:
	void OnPollStream_(StreamId streamId, uint64_t nowNs) override
	{
		const auto* binding = FindBinding(streamId);
		if (binding == nullptr || binding->catalogId != "#cpu_temp_celsius") {
			return;
		}
		if (tempPath_.empty()) {
			return;
		}
		if (!tempFile_.IsOpen()) {
			NotePollSourceReadFailure(tempReadState_, "cpu_hwmon: temperature sysfs not open '" + tempPath_ + "'");
			return;
		}
		const auto milliC = tempFile_.ReadFirstLine();
		if (!milliC) {
			NotePollSourceReadFailure(tempReadState_, "cpu_hwmon: failed to read '" + tempPath_ + "'");
			return;
		}
		const auto parsed = ParseUint64Field(*milliC);
		if (!parsed) {
			return;
		}
		NotePollSourceReadSuccess(tempReadState_);
		EmitMeasurement(binding->streamId, TimestampNs{nowNs}, static_cast<double>(*parsed) / 1000.0);
	}

	/// Cached temp1_input path from discover.
	std::string tempPath_;
	/// Open reader for tempPath_ between activate and deactivate.
	ReusableTextFile tempFile_;
	/// Latches poll I/O error logging until the next successful sample.
	PollSourceReadState tempReadState_{};
};
} // namespace

namespace {
const bool kRegisterCpuHwmonProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler& pollScheduler) { return std::make_unique<CpuHwmonStreamProvider>(pollScheduler); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_hwmon
