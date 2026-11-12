// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include "Measurement/StreamEvent.h"
#include "PollScheduler.h"
#include "StreamProviderBase.h"
#include "PollSourceReadState.h"
#include "ReusableTextFile.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::msr::intel_hwmon {
/// Sysfs paths for one Intel GPU hwmon instance keyed by PCI BDF.
struct IntelGpuHwmonBindingPaths
{
	/// PCI BDF for the render node / adapter.
	std::string pciBdf;
	/// Instantaneous power sysfs node (micro-watts), when available.
	std::string powerPath;
	/// Energy counter sysfs node (micro-joules) for delta power fallback.
	std::string energyPath;
	/// GPU temperature input (milli-degrees C).
	std::string tempPath;
	/// Probe order for core/GT frequency sysfs nodes (MHz after normalization).
	std::vector<std::string> coreClockPaths;
	/// Memory clock freq input path.
	std::string memClockPath;
	/// Core/GT max frequency sysfs node (MHz after normalization).
	std::string coreClockMaxPath;
	/// Memory max clock freq input path.
	std::string memClockMaxPath;
	/// Power cap sysfs node (micro-watts), when available.
	std::string powerCapPath;
	/// Power max sysfs node (micro-watts) when cap is unavailable.
	std::string powerLimitMaxPath;
	/// Total VRAM from drm mem_info (bytes), when available.
	std::string vramTotalPath;
};

/// Selects the preferred Intel GPU power limit and converts micro-watts to watts.
[[nodiscard]] std::optional<double> SelectIntelGpuPowerLimitWatts(std::optional<uint64_t> capMicroWatts,
																  std::optional<uint64_t> maxMicroWatts);

/// Discovers hwmon sysfs bindings for render nodes using \p driverName (i915 or xe).
[[nodiscard]] std::map<std::string, IntelGpuHwmonBindingPaths> DiscoverIntelGpuHwmonBindingsForDriver(
	const std::string& driverName);

/// Intel GPU hwmon metrics shared poll/discover implementation.
class IntelGpuHwmonStreamProviderBase : public StreamProviderBase
{
public:
	IntelGpuHwmonStreamProviderBase(PollScheduler& pollScheduler, std::string driverName,
									std::string_view providerNamespace, bool exposeCoreClockStreams);

	[[nodiscard]] std::string_view ProviderNamespace() const override { return providerNamespace_; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override;

	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override;

	void DeactivateAllBindings() override;

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																 WorkloadPid) override;
protected:
	[[nodiscard]] PollBootstrapKind PollBootstrapKindForBinding_(const ResolvedStreamBinding& binding) const override;
private:
	void EnsureFileOpen_(const std::string& path);
	void NoteSysfsIoFailure_(const std::string& path, std::string_view detail);
	void NoteSysfsIoSuccess_(const std::string& path);
	[[nodiscard]] std::optional<uint64_t> ReadUint64Path_(const std::string& path);
	[[nodiscard]] std::optional<double> ReadGpuFrequencyMhzFromPaths_(const std::vector<std::string>& paths);
	void OpenPollPaths_(const IntelGpuHwmonBindingPaths& paths, std::string_view catalogId);
	void OpenStaticPaths_(const IntelGpuHwmonBindingPaths& paths, std::string_view catalogId);
	[[nodiscard]] std::optional<StreamPayload> QueryStaticFromPaths_(const ResolvedStreamBinding& binding,
																	 const IntelGpuHwmonBindingPaths& paths);
	void OnPollStream_(StreamId streamId, uint64_t nowNs) override;
	void PollGpuPower_(const std::string& pciBdf, const IntelGpuHwmonBindingPaths& paths,
					   const ResolvedStreamBinding& powerBinding, uint64_t nowNs);

	struct EnergyState
	{
		double value = 0.0;
		uint64_t tNs = 0;
		bool hasBaseline = false;
	};

	std::string driverName_;
	std::string_view providerNamespace_;
	bool exposeCoreClockStreams_;
	std::map<ProviderDeviceId, IntelGpuHwmonBindingPaths> bindingsCache_;
	std::map<std::string, pmon::lin::pcom::ReusableTextFile> sysfsFiles_;
	std::map<std::string, pmon::lin::pcom::PollSourceReadState> sysfsReadState_;
	std::map<std::string, EnergyState> energyState_;
};
} // namespace pmon::lin::msr::intel_hwmon
