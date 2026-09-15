// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelGpuHwmonCommon.h"
#include "ProviderFactoryRegistry.h"

#include <memory>

namespace pmon::lin::msr::intel_hwmon {
namespace {
class I915GpuHwmonStreamProvider final : public IntelGpuHwmonStreamProviderBase
{
public:
	explicit I915GpuHwmonStreamProvider(PollScheduler& pollScheduler)
		: IntelGpuHwmonStreamProviderBase(pollScheduler, "i915", "intel_hwmon_i915", true)
	{}
};
} // namespace

namespace {
const bool kRegisterI915GpuHwmonProvider = [] {
	msr::RegisterPrimaryStreamProvider(10, [](msr::PollScheduler& pollScheduler) {
		return std::make_unique<I915GpuHwmonStreamProvider>(pollScheduler);
	});
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_hwmon
