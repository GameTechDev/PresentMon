// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "../CoreEvents.h"
#include "../CoreState.h"

#include <VulkanLayerCore/IVulkanAdapter.h>
#include <InjectedFramework/Log.h>
#include <VulkanLayerCore/Observe.h>
#include <VulkanLayerCore/ObserveFacets.h>
#include <VulkanLayerCore/PresentContext.h>

#include <CommonUtilities/MonotonicClock.h>
#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <vulkan/vulkan_core.h>

#include <atomic>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>

namespace pmon::lin::vlay {
using namespace util;
using F = IVulkanAdapter;

namespace {
/// Set after the first intercepted present is logged.
std::atomic<bool> gLoggedFirstPresent_{false};
/// ChainSignature of the last logged present-chain pattern: chain edits are logged when the pattern changes,
/// not on every present.
std::atomic<uint64_t> gLastChainSignature_{0};
/// Set after the first present with swapchains the core never saw created is logged.
std::atomic<bool> gLoggedUntracked_{false};

/// Runs one mutating present stage on every subscriber in registration order, attributing chain requests.
template <auto Hook>
void RunPresentStage_(const AdapterRegistry& registry, PresentContext& present)
{
	registry.ForEachSubscriber<Hook>(
		[&](IVulkanAdapter& adapter, const std::string& name) {
			present.SetRequester(&name);
			(adapter.*Hook)(present);
		},
		FanOutOrder::Registration);
}
} // namespace

/// Runs the Before observers, the adapter present stages, times the downstream present, then the After observers
/// (reverse order). The core owns vkQueuePresentKHR (its row is core-observable), so the
/// observers run here with the present batch as their facet.
VKAPI_ATTR VkResult VKAPI_CALL DetourQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
{
	CoreState& state = CoreState::Get();
	PresentTargets targets;
	const std::optional<PresentRoute> route =
		pPresentInfo != nullptr ? state.RoutePresent(queue, *pPresentInfo, targets) : std::nullopt;
	if (!route || route->device->dispatch.QueuePresentKHR == nullptr) {
		ifr::Log(log::Level::Error, "vkQueuePresentKHR: missing downstream dispatch for queue {}",
				 static_cast<void*>(queue));
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	if (!gLoggedFirstPresent_.exchange(true)) {
		ifr::Log(log::Level::Debug, "first vkQueuePresentKHR intercepted on queue {} (family {}, swapchains={})",
				 static_cast<void*>(queue), route->queue.familyIndex, pPresentInfo->swapchainCount);
	}
	// Swapchains first seen here get their identity now; surface.observed pairs with their later surface.destroyed.
	if (!route->untrackedIndices.empty() && !gLoggedUntracked_.exchange(true)) {
		ifr::Log(log::Level::Warn,
				 "vkQueuePresentKHR: {} swapchain(s) were not created through the layer; assigned ids now",
				 route->untrackedIndices.size());
	}
	for (const uint32_t index : route->untrackedIndices) {
		const auto handle = reinterpret_cast<uint64_t>(pPresentInfo->pSwapchains[index]);
		const SurfaceId surfaceId = targets[index].surfaceId;
		ifr::LogEvent(log::Level::Info, diag::kSurfaceObserved,
					  diag::LogFields{}
						  .Add("surface_id", surfaceId)
						  .Add("context_id", route->device->id)
						  .Add("untracked", true)
						  .Add("handle", std::format("0x{:x}", handle)),
					  "swapchain 0x{:x} first seen at present as surface {} on context {} (creation not intercepted)",
					  handle, surfaceId, route->device->id);
	}

	const std::shared_ptr<const AdapterRegistry> registry = state.Registry();
	PresentContext present(route->queue, route->device, *pPresentInfo, targets);
	const ObserveFacets facets{.present = &present};
	// Before observers see the application's present (before any stage edits it) and no downstream timing yet.
	ObserveCommand<&VkuDeviceDispatchTable::QueuePresentKHR>::RunBefore(*route->device, &facets, queue, pPresentInfo);
	if (registry) {
		// Present stages: target complete, augmentation (MutatePresentAugment, plus the requested offscreen target),
		// composed. Each stage sees the wait set the previous one left.
		RunPresentStage_<&F::MutatePresentTargetComplete>(*registry, present);
		RunPresentStage_<&F::MutatePresentAugment>(*registry, present);
		if (const std::optional<AugmentationTarget>& target = present.RequestedAugmentationTarget()) {
			uint32_t rendered = 0;
			registry->ForEachSubscriber<&F::MutatePresentRenderAugmentation>(
				[&](IVulkanAdapter& adapter, const std::string&) {
					if (adapter.MutatePresentRenderAugmentation(present, *target)) {
						++rendered;
					}
				},
				FanOutOrder::Registration);
			present.SetAugmentationsRendered(rendered);
		}
		RunPresentStage_<&F::MutatePresentComposed>(*registry, present);
		present.SetRequester(nullptr);
		// Adapters usually chain the same structures every frame: log applied and refused requests when the
		// pattern changes (first present included) rather than per present.
		if (present.HasChainRequests()) {
			if (const uint64_t signature = present.ChainSignature();
				gLastChainSignature_.exchange(signature, std::memory_order_relaxed) != signature) {
				LogEditRecords(present.ChainRecords(), "present stages");
			}
		}
	}

	const VkPresentInfoKHR downstreamInfo = present.BuildDownstreamPresentInfo();
	const int64_t startNs = MonotonicNowNs();
	const VkResult result = route->device->dispatch.QueuePresentKHR(queue, &downstreamInfo);
	const int64_t endNs = MonotonicNowNs();
	present.RecordDownstreamTiming(startNs, endNs);

	ObserveCommand<&VkuDeviceDispatchTable::QueuePresentKHR>::RunAfter(*route->device, &facets, result, queue,
																	   pPresentInfo);
	if (ifr::LogEnabled(log::Level::Trace)) {
		for (uint32_t i = 0; i < present.SwapchainCount(); ++i) {
			const PresentTarget target = present.TargetAt(i);
			ifr::LogEvent(log::Level::Trace, diag::kPresentObserved,
						  diag::LogFields{}
							  .Add("surface_id", target.surfaceId)
							  .Add("serial", target.serial)
							  .Add("context_id", route->device->id)
							  .Add("image_index", present.ImageIndexAt(i))
							  .Add("result", (int)result)
							  .Add("downstream_ns", endNs - startNs),
						  "present surface {} serial {} image {} result {}", target.surfaceId, target.serial,
						  present.ImageIndexAt(i), (int)result);
		}
	}
	return result;
}
} // namespace pmon::lin::vlay
