// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/Framework.h>

#include <VulkanLayerCore/IVulkanAdapter.h>

#include <string>

namespace pmon::lin::vlay {
/** Vulkan adapter of the runtime's housekeeping: the explicit calls that keep the process runtime current while the
 * layer runs. No component logic lives here.
 *
 * - Before any present-stage work, arms a newly arrived inspection request at the present (only subscribed when
 *   inspection is enabled; at TargetComplete, or at Composed for composed-only inspection), so every component answers
 *   for the same present.
 * - At target complete and composed, reports each target's start to the process runtime.
 * - At device teardown, flushes the Frame channel and logs its counters.
 *
 * Registered before every module adapter: forward hooks (arming) then run first and reverse hooks (snapshot,
 * teardown) last. */
class HousekeepingAdapter final : public IVulkanAdapter
{
public:
	/// Adapter over `runtime` (which outlives it).
	explicit HousekeepingAdapter(ifr::Framework& runtime);

	[[nodiscard]] std::string Name() const override;
	/// Subscribes LifecycleDeviceDestroying, plus the arming hook when inspection is enabled (MutatePresentComposed for
	/// composed-only).
	void Subscribe(HookSet& hooks) override;
	/// Flushes and reports the Frame channel for the device's context.
	void LifecycleDeviceDestroying(const DeviceContext& device) override;
	/// Arms a pending inspection request at each swapchain's present.
	void MutatePresentTargetComplete(PresentContext& present) override;
	/// Arms a pending inspection request at each swapchain's present (composed-only inspection).
	void MutatePresentComposed(PresentContext& present) override;
private:
	/// Arms a pending inspection request at each swapchain's present of `present`.
	void ArmPresent_(PresentContext& present) const;
	/// Process runtime.
	ifr::Framework& runtime_;
};
} // namespace pmon::lin::vlay
