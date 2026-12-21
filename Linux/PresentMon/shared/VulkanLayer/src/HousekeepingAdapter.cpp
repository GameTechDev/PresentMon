// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "HousekeepingAdapter.h"

#include <CommonUtilities/MonotonicClock.h>

#include <cstdint>

namespace pmon::lin::vlay {
using namespace util;

HousekeepingAdapter::HousekeepingAdapter(ifr::Framework& runtime)
	: runtime_(runtime)
{}

std::string HousekeepingAdapter::Name() const { return "housekeeping"; }

void HousekeepingAdapter::Subscribe(HookSet& hooks)
{
	using F = IVulkanAdapter;
	hooks.Subscribe<&F::LifecycleDeviceDestroying>();
	const ifr::InspectionPort& inspection = runtime_.Services().Inspection();
	if (inspection.Enabled()) {
		// Composed-only inspection captures at Composed, so requests arm there; otherwise at TargetComplete.
		if (inspection.ComposedOnly()) {
			hooks.Subscribe<&F::MutatePresentComposed>();
		} else {
			hooks.Subscribe<&F::MutatePresentTargetComplete>();
		}
	}
}

void HousekeepingAdapter::LifecycleDeviceDestroying(const DeviceContext& device)
{
	runtime_.OnContextTeardown(device.id);
}

void HousekeepingAdapter::MutatePresentTargetComplete(PresentContext& present) { ArmPresent_(present); }

void HousekeepingAdapter::MutatePresentComposed(PresentContext& present) { ArmPresent_(present); }

void HousekeepingAdapter::ArmPresent_(PresentContext& present) const
{
	const int64_t startNs = MonotonicNowNs();
	for (uint32_t i = 0; i < present.SwapchainCount(); ++i) {
		const PresentTarget target = present.TargetAt(i);
		runtime_.OnPresentStarting(
			ifr::PresentStarting{.surface = target.surfaceId, .serial = target.serial, .startNs = startNs});
	}
}
} // namespace pmon::lin::vlay
