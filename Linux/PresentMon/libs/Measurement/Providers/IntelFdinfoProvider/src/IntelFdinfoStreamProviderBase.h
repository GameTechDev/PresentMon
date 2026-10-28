// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include "Measurement/StreamEvent.h"
#include "PollScheduler.h"
#include "StreamProviderBase.h"
#include "IntelFdinfoGather.h"
#include "IntelFdinfoGatherSession.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::msr::intel_fdinfo {
/// Previous-sample state for delta-based i915 engine-ns GPU util.
struct I915GpuCounterState
{
	/// Last drm-engine-render aggregate (nanoseconds).
	double engineNs = 0.0;
	/// Timestamp of last sample (monotonic ns).
	uint64_t timestampNs = 0;
	/// True after the first sample establishes a baseline.
	bool hasBaseline = false;
};

/// Shared fdinfo poll/discover shell for driver-scoped Intel primaries.
class IntelFdinfoStreamProviderBase : public StreamProviderBase
{
public:
	IntelFdinfoStreamProviderBase(PollScheduler& pollScheduler, std::string driverName,
								  std::string_view providerNamespace);

	[[nodiscard]] std::string_view ProviderNamespace() const override { return providerNamespace_; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid workloadPid) override;

	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override;

	void DeactivateAllBindings() override;
protected:
	[[nodiscard]] PollBootstrapKind PollBootstrapKindForBinding_(const ResolvedStreamBinding& binding) const override;
	void OnBoundWorkloadPidChanged(WorkloadPid workloadPid) override;

	[[nodiscard]] const std::string& DriverName() const { return driverName_; }

	[[nodiscard]] const std::vector<std::string>& FdinfoPaths() const { return fdinfoPaths_; }

	[[nodiscard]] const std::map<std::string, pmon::lin::pcom::IntelFdinfoGpuState>& GpusForPollWake_(uint64_t nowNs);

	virtual void PollGpuUtilForBdf_(const ResolvedStreamBinding& utilBinding, const std::string& pciBdf,
									const pmon::lin::pcom::IntelFdinfoGpuState& gpu, uint64_t nowNs) = 0;
private:
	void MaybeRefreshFdinfoPaths_(uint64_t nowNs);
	void RediscoverFdinfoPathsForWorkload_(uint64_t nowNs, int workloadPid);

	void OnPollStream_(StreamId streamId, uint64_t nowNs) override;

	[[nodiscard]] static int ProbePid_(WorkloadPid workloadPid);

	std::string driverName_;
	std::string_view providerNamespace_;
	std::vector<std::string> fdinfoPaths_;
	std::map<ProviderDeviceId, std::string> bdfByDeviceId_;
	pmon::lin::pcom::IntelFdinfoGatherSession gatherSession_;
	uint64_t lastGatherNs_ = 0;
	uint64_t lastFdinfoDiscoverNs_ = 0;
	/// Set on deactivate; cleared after one path rescan on the next activate (same workload PID).
	bool pendingFdinfoDiscoverOnActivate_ = false;
	std::map<std::string, pmon::lin::pcom::IntelFdinfoGpuState> lastGatherResult_;
};
} // namespace pmon::lin::msr::intel_fdinfo
