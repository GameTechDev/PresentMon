// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "PollScheduler.h"
#include "PollSourceReadState.h"
#include "ReusableTextFile.h"
#include <Measurement/StreamCatalog.h>
#include "StreamProviderBase.h"
#include "IntelRaplGather.h"
#include "IntelRaplPermission.h"
#include "ProviderFactoryRegistry.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace pmon::lin::msr::intel_rapl {
namespace {
using pmon::lin::pcom::DiscoverIntelRaplPackageEnergyPath;
using pmon::lin::pcom::LogIntelRaplPermissionHintOnce;
using pmon::lin::pcom::NotePollSourceReadFailure;
using pmon::lin::pcom::NotePollSourceReadSuccess;
using pmon::lin::pcom::PollSourceReadState;
using pmon::lin::pcom::ReadRaplEnergyUj;
using pmon::lin::pcom::ReadRaplMaxEnergyRangeUj;
using pmon::lin::pcom::ReusableTextFile;

/// Intel RAPL package energy sysfs → CPU package power gauge (device-less).
class RaplStreamProvider final : public StreamProviderBase
{
public:
	explicit RaplStreamProvider(PollScheduler& pollScheduler)
		: StreamProviderBase(pollScheduler)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "intel_rapl"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override
	{
		energyPath_.clear();
		maxEnergyRangeUj_.reset();
		readState_ = {};
		if (const auto discovered = DiscoverIntelRaplPackageEnergyPath()) {
			energyPath_ = *discovered;
			maxEnergyRangeUj_ = ReadRaplMaxEnergyRangeUj(energyPath_);
		}
		const bool raplAvailable = !energyPath_.empty();
		if (!raplAvailable) {
			LogIntelRaplPermissionHintOnce();
		}
		ProviderDeviceCatalog device{};
		device.fingerprint = std::nullopt;
		device.streams = {{.catalogId = "#cpu_package_power_w",
						   .csvColumnName = "CPUPower",
						   .exportOrdinal = 2000,
						   .priority = 10,
						   .streamBinding = StreamBindingRequirement::None,
						   .delivery = StreamDelivery::Event,
						   .inputCatalogIds = {},
						   .available = raplAvailable,
						   .valueFormat = ::pmon::lin::pcom::fmt::kPowerWatt,
						   .pollSchedule = ::pmon::lin::pcom::poll::kPolledPower}};
		return {device};
	}

	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override
	{
		EnsureEnergyFileOpen_();
		StreamProviderBase::ActivateStreamBinding(binding, sink, workloadPid, pollPeriodNs);
	}

	void DeactivateAllBindings() override
	{
		energyFile_.Close();
		hasBaseline_ = false;
		lastEnergyUj_ = 0;
		lastTimestampNs_ = 0;
		StreamProviderBase::DeactivateAllBindings();
	}
protected:
	[[nodiscard]] PollBootstrapKind PollBootstrapKindForBinding_(const ResolvedStreamBinding& binding) const override
	{
		if (binding.catalogId == "#cpu_package_power_w") {
			return PollBootstrapKind::DeltaFastPollSequence;
		}
		return PollBootstrapKind::None;
	}
private:
	void EnsureEnergyFileOpen_()
	{
		if (energyPath_.empty() || energyFile_.IsOpen()) {
			return;
		}
		(void)energyFile_.Open(energyPath_);
	}

	void OnPollStream_(StreamId streamId, uint64_t nowNs) override
	{
		const auto* binding = FindBinding(streamId);
		if (binding == nullptr || binding->catalogId != "#cpu_package_power_w") {
			return;
		}
		if (energyPath_.empty()) {
			return;
		}
		if (!energyFile_.IsOpen() && !energyFile_.Open(energyPath_)) {
			NotePollSourceReadFailure(readState_, "intel_rapl: failed to open '" + energyPath_ +
													  "' for cpu package power sampling");
			return;
		}
		const auto energyUj = ReadRaplEnergyUj(energyFile_);
		if (!energyUj) {
			NotePollSourceReadFailure(readState_, "intel_rapl: failed to read energy_uj from '" + energyPath_ + "'");
			energyFile_.Close();
			return;
		}
		NotePollSourceReadSuccess(readState_);
		if (!hasBaseline_) {
			lastEnergyUj_ = *energyUj;
			lastTimestampNs_ = nowNs;
			hasBaseline_ = true;
			return;
		}
		double deltaUj = static_cast<double>(*energyUj) - static_cast<double>(lastEnergyUj_);
		if (deltaUj < 0.0 && maxEnergyRangeUj_) {
			deltaUj += static_cast<double>(*maxEnergyRangeUj_);
		}
		const uint64_t deltaNs = nowNs > lastTimestampNs_ ? nowNs - lastTimestampNs_ : 0;
		lastEnergyUj_ = *energyUj;
		lastTimestampNs_ = nowNs;
		if (deltaNs > 0 && deltaUj >= 0.0) {
			const double deltaSeconds = static_cast<double>(deltaNs) / 1e9;
			const double watts = deltaUj / deltaSeconds / 1'000'000.0;
			EmitMeasurement(binding->streamId, TimestampNs{nowNs}, watts);
		}
	}

	/// Package energy_uj sysfs path from discover.
	std::string energyPath_;
	/// Open reader for energyPath_ (activate through deactivate).
	ReusableTextFile energyFile_;
	/// Max energy counter range for wrap-aware deltas (optional on some kernels).
	std::optional<uint64_t> maxEnergyRangeUj_;
	/// Poll I/O logging state for package energy sysfs.
	PollSourceReadState readState_{};
	/// True after the first energy sample establishes a baseline.
	bool hasBaseline_ = false;
	/// Previous energy_uj counter sample for delta power.
	uint64_t lastEnergyUj_ = 0;
	/// Timestamp of the previous energy sample (ns).
	uint64_t lastTimestampNs_ = 0;
};
} // namespace

namespace {
const bool kRegisterRaplProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler& pollScheduler) { return std::make_unique<RaplStreamProvider>(pollScheduler); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_rapl
