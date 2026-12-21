// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanPresentAdapter.h"

#include <Measurement/Present/PresentProto.h>

#include <InjectedFramework/Framework.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Log.h>
#include <InjectedFramework/ModuleServices.h>
#include <VulkanLayerCore/ModuleRegistry.h>
#include <VulkanLayerCore/Observe.h>

#include <Ipc/RawEventPublisher.h>
#include <Ipc/Wire.h>

#include <CommonUtilities/log/LogLevel.h>

#include <unistd.h>

#include <cstdint>
#include <memory>

namespace pmon::lin::msr::present::vk {
using namespace util;

namespace {
/// Wire classification of a present result.
[[nodiscard]] PresentStatus Classify_(const VkResult result)
{
	if (result == VK_SUBOPTIMAL_KHR) {
		return PresentStatus::Suboptimal;
	}
	return result >= 0 ? PresentStatus::Presented : PresentStatus::Failed;
}

/// Publishes one Frame-channel payload unless the runtime quiesced for process exit.
template <class Payload>
void EmitFrame_(ifr::ModuleServices& services, const Payload& payload)
{
	if (!services.Quiescing()) {
		(void)services.RawEvents().Emit(payload);
	}
}
} // namespace

VulkanPresentAdapter::VulkanPresentAdapter(ifr::ModuleServices& services)
	: services_(services)
{}

std::string VulkanPresentAdapter::Name() const { return "present"; }

void VulkanPresentAdapter::Subscribe(vlay::HookSet& hooks)
{
	using F = vlay::IVulkanAdapter;
	using D = VkuDeviceDispatchTable;
	hooks.Subscribe<&F::LifecycleDeviceCreated>();
	hooks.After<&D::CreateSwapchainKHR>(
		[this](const vlay::ObserveContext& ctx, const VkResult result, auto&&...) { SurfaceObserved_(ctx, result); });
	hooks.Before<&D::DestroySwapchainKHR>(
		[this](const vlay::ObserveContext& ctx, auto&&...) { SurfaceDestroyed_(ctx); });
	hooks.After<&D::QueuePresentKHR>(
		[this](const vlay::ObserveContext& ctx, const VkResult result, auto&&...) { Presented_(ctx, result); });
}

void VulkanPresentAdapter::LifecycleDeviceCreated(const vlay::DeviceContext& device)
{
	EmitFrame_(services_, present::ContextObserved{
							  .contextId = device.id,
							  .handle = reinterpret_cast<uint64_t>(device.device),
							  .deviceName = ipc::BoundedString<64>(device.deviceName),
						  });
}

void VulkanPresentAdapter::SurfaceObserved_(const vlay::ObserveContext& ctx, const VkResult result)
{
	const vlay::SwapchainContext* swapchainFacet = ctx.Swapchain();
	// A failed create, or one the layer did not record, publishes no surface.
	if (result != VK_SUCCESS || swapchainFacet == nullptr) {
		return;
	}
	const vlay::SwapchainContext& swapchain = *swapchainFacet;
	EmitFrame_(services_, present::SurfaceObserved{
							  .surfaceId = swapchain.surfaceId,
							  .contextId = swapchain.contextId,
							  .swapchainHandle = reinterpret_cast<uint64_t>(swapchain.swapchain),
							  .width = swapchain.extent.width,
							  .height = swapchain.extent.height,
							  .format = (uint32_t)swapchain.format,
							  .imageCount = (uint32_t)swapchain.images.size(),
						  });
}

void VulkanPresentAdapter::SurfaceDestroyed_(const vlay::ObserveContext& ctx)
{
	const vlay::SwapchainContext* swapchainFacet = ctx.Swapchain();
	if (swapchainFacet == nullptr) {
		return;
	}
	const vlay::SwapchainContext& swapchain = *swapchainFacet;
	EmitFrame_(services_, present::SurfaceDestroyed{
							  .surfaceId = swapchain.surfaceId,
							  .swapchainHandle = reinterpret_cast<uint64_t>(swapchain.swapchain),
						  });
}

void VulkanPresentAdapter::Presented_(const vlay::ObserveContext& ctx, const VkResult result)
{
	const vlay::PresentContext* presentFacet = ctx.Present();
	if (presentFacet == nullptr) {
		return;
	}
	const vlay::PresentContext& present = *presentFacet;
	// The application's per-swapchain results, when it asked for them, refine the call's overall result.
	const VkResult* perSwapchainResults = present.AppPresentInfo().pResults;
	for (uint32_t i = 0; i < present.SwapchainCount(); ++i) {
		const vlay::PresentTarget target = present.TargetAt(i);
		const VkResult swapchainResult = perSwapchainResults != nullptr ? perSwapchainResults[i] : result;
		const PresentObserved observed{
			.surfaceId = target.surfaceId,
			.serial = target.serial,
			.startNs = present.DownstreamStartNs(),
			.endNs = present.DownstreamEndNs(),
			.queueHandle = reinterpret_cast<uint64_t>(present.Queue().queue),
			.swapchainHandle = reinterpret_cast<uint64_t>(present.SwapchainAt(i)),
			.imageIndex = present.ImageIndexAt(i),
			.apiResult = (int32_t)swapchainResult,
			.status = Classify_(swapchainResult),
		};
		// Original order: nothing logs or emits once quiescing; the first present is logged once, then emitted.
		if (services_.Quiescing()) {
			return;
		}
		if (!loggedFirstPresent_.exchange(true)) {
			ifr::Log(log::Level::Info,
					 "first present observed on surface {} (pid {}, {} injected framework, frame channel {})",
					 observed.surfaceId, (int)getpid(), ipc::GraphicsApiToken(services_.Api()),
					 ipc::ClientChannelStateToken(services_.ChannelState(ipc::ChannelKind::Frame)));
		}
		EmitFrame_(services_, observed);
	}
}

namespace {
/// Builds the present adapter; present is always installed when its token is requested.
std::unique_ptr<vlay::IVulkanAdapter> CreatePresentAdapter_(vlay::ModuleInstallContext& context)
{
	return std::make_unique<VulkanPresentAdapter>(context.runtime.Services());
}

/// Present measurement is first in hook order (100); overlay (300) and inspection (400) follow it.
const vlay::VulkanModuleRegistrar kPresentRegistrar{vlay::VulkanModuleInfo{
	.token = ifr::kPresentModule,
	.order = 100,
	.create = &CreatePresentAdapter_,
}};
} // namespace
} // namespace pmon::lin::msr::present::vk
