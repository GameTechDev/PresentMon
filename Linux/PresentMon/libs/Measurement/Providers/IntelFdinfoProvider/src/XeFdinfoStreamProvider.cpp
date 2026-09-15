// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT


#include "IntelFdinfoStreamProviderBase.h"
#include "IntelFdinfoGather.h"
#include "ProviderFactoryRegistry.h"

#include <map>
#include <memory>

namespace pmon::lin::msr::intel_fdinfo {
namespace {
class XeFdinfoStreamProvider final : public IntelFdinfoStreamProviderBase
{
public:
	explicit XeFdinfoStreamProvider(PollScheduler& pollScheduler)
		: IntelFdinfoStreamProviderBase(pollScheduler, "xe", "intel_fdinfo_xe")
	{}

	void DeactivateAllBindings() override
	{
		xeClientBaselines_.clear();
		xeUtilPrimed_.clear();
		IntelFdinfoStreamProviderBase::DeactivateAllBindings();
	}
protected:
	void OnBoundWorkloadPidChanged(WorkloadPid workloadPid) override
	{
		xeClientBaselines_.clear();
		xeUtilPrimed_.clear();
		IntelFdinfoStreamProviderBase::OnBoundWorkloadPidChanged(workloadPid);
	}

	void PollGpuUtilForBdf_(const ResolvedStreamBinding& utilBinding, const std::string& pciBdf,
							const pmon::lin::pcom::IntelFdinfoGpuState& gpu, uint64_t nowNs) override
	{
		(void)gpu;
		const auto samples = pmon::lin::pcom::GatherIntelFdinfoClientRcsFromPaths(FdinfoPaths());
		std::vector<pmon::lin::pcom::IntelFdinfoClientRcs> forBdf;
		for (const auto& row : samples) {
			if (row.pciBdf == pciBdf) {
				forBdf.push_back(row);
			}
		}
		if (forBdf.empty()) {
			return;
		}
		auto& baselines = xeClientBaselines_[pciBdf];
		if (!xeUtilPrimed_[pciBdf]) {
			(void)pmon::lin::pcom::ComputeXeRcsUtilLoadPercent(forBdf, baselines);
			xeUtilPrimed_[pciBdf] = true;
			return;
		}
		const double util = pmon::lin::pcom::ComputeXeRcsUtilLoadPercent(forBdf, baselines);
		EmitMeasurement(utilBinding.streamId, TimestampNs{nowNs}, util);
	}
private:
	std::map<std::string, std::map<std::string, pmon::lin::pcom::IntelFdinfoClientRcs>> xeClientBaselines_;
	std::map<std::string, bool> xeUtilPrimed_;
};
} // namespace

namespace {
const bool kRegisterXeFdinfoProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler& pollScheduler) { return std::make_unique<XeFdinfoStreamProvider>(pollScheduler); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_fdinfo
