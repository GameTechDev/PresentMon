// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelGpuHwmonCommon.h"
#include "ProviderFactoryRegistry.h"

#include <memory>

namespace pmon::lin::msr::intel_hwmon {
namespace {
class XeGpuHwmonStreamProvider final : public IntelGpuHwmonStreamProviderBase
{
public:
	explicit XeGpuHwmonStreamProvider(PollScheduler& pollScheduler)
		: IntelGpuHwmonStreamProviderBase(pollScheduler, "xe", "intel_hwmon_xe", false)
	{}
};
} // namespace

namespace {
const bool kRegisterXeGpuHwmonProvider = [] {
	msr::RegisterPrimaryStreamProvider(10, [](msr::PollScheduler& pollScheduler) {
		return std::make_unique<XeGpuHwmonStreamProvider>(pollScheduler);
	});
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_hwmon
