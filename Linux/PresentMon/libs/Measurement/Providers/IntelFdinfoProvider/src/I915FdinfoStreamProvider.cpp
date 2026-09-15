// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT


#include "IntelFdinfoStreamProviderBase.h"
#include "ProviderFactoryRegistry.h"

#include <map>
#include <memory>

namespace pmon::lin::msr::intel_fdinfo {
namespace {
class I915FdinfoStreamProvider final : public IntelFdinfoStreamProviderBase
{
public:
	explicit I915FdinfoStreamProvider(PollScheduler& pollScheduler)
		: IntelFdinfoStreamProviderBase(pollScheduler, "i915", "intel_fdinfo_i915")
	{}

	void PollGpuUtilForBdf_(const ResolvedStreamBinding& utilBinding, const std::string& pciBdf,
							const pmon::lin::pcom::IntelFdinfoGpuState& gpu, uint64_t nowNs) override
	{
		(void)pciBdf;
		if (gpu.engineNs == 0) {
			return;
		}
		auto& state = i915State_[pciBdf];
		if (!state.hasBaseline) {
			state.engineNs = static_cast<double>(gpu.engineNs);
			state.timestampNs = nowNs;
			state.hasBaseline = true;
			return;
		}
		const double deltaEngine = static_cast<double>(gpu.engineNs) - state.engineNs;
		const uint64_t deltaNs = nowNs > state.timestampNs ? nowNs - state.timestampNs : 0;
		state.engineNs = static_cast<double>(gpu.engineNs);
		state.timestampNs = nowNs;
		if (deltaNs > 0 && deltaEngine >= 0.0) {
			const double util = (deltaEngine / static_cast<double>(deltaNs)) * 100.0;
			EmitMeasurement(utilBinding.streamId, TimestampNs{nowNs}, util > 100.0 ? 100.0 : util);
		}
	}

	void DeactivateAllBindings() override
	{
		i915State_.clear();
		IntelFdinfoStreamProviderBase::DeactivateAllBindings();
	}

	std::map<std::string, I915GpuCounterState> i915State_;
};
} // namespace

namespace {
const bool kRegisterI915FdinfoProvider = [] {
	msr::RegisterPrimaryStreamProvider(10, [](msr::PollScheduler& pollScheduler) {
		return std::make_unique<I915FdinfoStreamProvider>(pollScheduler);
	});
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_fdinfo
