// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanOverlayAdapter.h"

#include "DeviceOverlay.h"
#include "SwapchainOverlay.h"

#include <InjectedFramework/Framework.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Log.h>
#include <VulkanLayerCore/ModuleRegistry.h>
#include <VulkanLayerCore/PresentContext.h>

#include <CommonUtilities/MonotonicClock.h>
#include <CommonUtilities/log/LogLevel.h>

#include <array>
#include <exception>
#include <memory>
#include <utility>

namespace pmon::lin::ovl::vk {
using namespace util;

VulkanOverlayAdapter::VulkanOverlayAdapter(ifr::ModuleServices& services)
	: session_(services)
{}

VulkanOverlayAdapter::~VulkanOverlayAdapter()
{
	// The adapter lives in a process-wide registry destroyed during exit, possibly after the driver tore down
	// devices the application never destroyed. Calling downstream destroy functions then can crash, so
	// whatever is still alive is released without Vulkan calls; the OS reclaims it.
	for (auto& entry : swapchains_) {
		(void)entry.second.release();
	}
	for (auto& entry : devices_) {
		(void)entry.second.release();
	}
}

std::string VulkanOverlayAdapter::Name() const { return "overlay"; }

void VulkanOverlayAdapter::Subscribe(vlay::HookSet& hooks)
{
	using F = vlay::IVulkanAdapter;
	using D = VkuDeviceDispatchTable;
	hooks.Subscribe<&F::LifecycleDeviceCreated>();
	hooks.Subscribe<&F::LifecycleDeviceDestroying>();
	hooks.Subscribe<&F::MutateSwapchainCreateInfo>();
	hooks.After<&D::CreateSwapchainKHR>(
		[this](const vlay::ObserveContext& ctx, const VkResult result, auto&&...) { SwapchainCreated_(ctx, result); });
	hooks.Subscribe<&F::LifecycleSwapchainDestroying>();
	hooks.Subscribe<&F::MutatePresentAugment>();
	hooks.Subscribe<&F::MutatePresentRenderAugmentation>();
}

void VulkanOverlayAdapter::LifecycleDeviceCreated(const vlay::DeviceContext& device)
{
	// The renderer needs instance-level queries (memory properties). Without a parent instance it could only fail
	// at the first present, after the swapchain usage edit; decline the device up front instead.
	if (!device.instance) {
		ifr::Log(log::Level::Warn, "overlay: VkDevice {} has no known parent instance; overlay disabled on it",
				 static_cast<void*>(device.device));
		return;
	}
	const std::lock_guard lock(mutex_);
	deviceContexts_.insert_or_assign(device.device, device);
}

void VulkanOverlayAdapter::LifecycleDeviceDestroying(const vlay::DeviceContext& device)
{
	const std::lock_guard lock(mutex_);
	const std::size_t leaked = std::erase_if(
		swapchains_, [&](const auto& entry) { return entry.second->GetSwapchain().device == device.device; });
	if (leaked > 0) {
		ifr::Log(log::Level::Warn, "overlay: VkDevice {} destroyed with {} live swapchain overlay(s)",
				 static_cast<void*>(device.device), leaked);
	}
	devices_.erase(device.device);
	std::erase_if(swapchainContexts_, [&](const auto& entry) { return entry.second.device == device.device; });
	deviceContexts_.erase(device.device);
}

void VulkanOverlayAdapter::MutateSwapchainCreateInfo(const vlay::DeviceContext& device, vlay::SwapchainCreateEdit& edit)
{
	const std::lock_guard lock(mutex_);
	if (!deviceContexts_.contains(device.device) || (edit.Info().flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) != 0) {
		return;
	}
	// A refusal (surface lacks the usage) is logged by the core; the create observer then skips the swapchain.
	(void)edit.AddUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
}

void VulkanOverlayAdapter::SwapchainCreated_(const vlay::ObserveContext& ctx, const VkResult result)
{
	const vlay::SwapchainContext* swapchainFacet = ctx.Swapchain();
	// Only a created swapchain the core recorded is eligible; a failed create never made one.
	if (result != VK_SUCCESS || swapchainFacet == nullptr) {
		return;
	}
	const vlay::SwapchainContext& swapchain = *swapchainFacet;
	const std::lock_guard lock(mutex_);
	if (!deviceContexts_.contains(ctx.Device())) {
		return;
	}
	if ((swapchain.createFlags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) != 0 ||
		(swapchain.imageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0 || swapchain.images.empty()) {
		ifr::Log(log::Level::Info,
				 "overlay: skipping swapchain 0x{:x} (protected, no color attachment usage, or no images)",
				 reinterpret_cast<uint64_t>(swapchain.swapchain));
		return;
	}
	swapchainContexts_.insert_or_assign(swapchain.swapchain, swapchain);
	ifr::Log(log::Level::Debug, "overlay: swapchain 0x{:x} eligible (renderer built when drawn)",
			 reinterpret_cast<uint64_t>(swapchain.swapchain));
}

void VulkanOverlayAdapter::LifecycleSwapchainDestroying(const vlay::DeviceContext&,
														const vlay::SwapchainContext& context)
{
	const VkSwapchainKHR swapchain = context.swapchain;
	const std::lock_guard lock(mutex_);
	swapchainContexts_.erase(swapchain);
	if (swapchains_.erase(swapchain) > 0) {
		ifr::Log(log::Level::Debug, "overlay: swapchain 0x{:x} released", reinterpret_cast<uint64_t>(swapchain));
	}
}

void VulkanOverlayAdapter::MutatePresentAugment(vlay::PresentContext& present)
{
	if (present.SwapchainCount() == 0) {
		return;
	}
	const vlay::PresentTarget target = present.TargetAt(0);
	const std::lock_guard lock(mutex_);
	const int64_t nowNs = MonotonicNowNs();
	if (!session_.BeginFrame()) {
		session_.AnswerUndrawn(target.surfaceId, target.serial, "this process is not the overlay's locked presenter");
		return;
	}

	// Draw on the first swapchain of a multi-swapchain batch only.
	const VkSwapchainKHR swapchain = present.SwapchainAt(0);
	const auto contextIt = swapchainContexts_.find(swapchain);
	if (contextIt == swapchainContexts_.end()) {
		session_.AnswerUndrawn(target.surfaceId, target.serial, "the overlay does not draw on this swapchain");
		return;
	}
	if ((present.Queue().familyFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
		if (!loggedNonGraphicsQueue_) {
			loggedNonGraphicsQueue_ = true;
			ifr::Log(log::Level::Warn, "overlay: present queue family {} has no graphics capability; overlay skipped",
					 present.Queue().familyIndex);
		}
		session_.AnswerUndrawn(target.surfaceId, target.serial, "the present queue has no graphics capability");
		return;
	}
	const vlay::SwapchainContext& context = contextIt->second;
	// RenderFrame rebuilds the session's one ImGui frame, so the previous draw data is gone either way.
	drawnFrame_ = nullptr;
	const ImDrawData* drawData = session_.RenderFrame(OverlayFrameTarget{
		.surface = target.surfaceId,
		.presentSerial = target.serial,
		.width = context.extent.width,
		.height = context.extent.height,
		.nowNs = nowNs,
	});
	if (drawData == nullptr) {
		return;
	}

	auto swapchainIt = swapchains_.find(swapchain);
	if (swapchainIt == swapchains_.end()) {
		try {
			auto deviceIt = devices_.find(context.device);
			if (deviceIt == devices_.end()) {
				deviceIt =
					devices_
						.emplace(context.device,
								 std::make_unique<DeviceOverlay>(deviceContexts_.at(context.device), session_.Fonts()))
						.first;
			}
			swapchainIt =
				swapchains_.emplace(swapchain, std::make_unique<SwapchainOverlay>(*deviceIt->second, context)).first;
			ifr::Log(log::Level::Info, "overlay initialized (swapchain=0x{:x}, format={}, extent={}x{}, images={})",
					 reinterpret_cast<uint64_t>(swapchain), (int)context.format, context.extent.width,
					 context.extent.height, context.images.size());
		} catch (const std::exception& e) {
			// Not retried: forget the swapchain so later presents skip it without another attempt.
			ifr::Log(log::Level::Error, "overlay disabled for swapchain 0x{:x}: {}",
					 reinterpret_cast<uint64_t>(swapchain), e.what());
			swapchainContexts_.erase(contextIt);
			session_.FrameDone(target.serial, false);
			return;
		}
	}

	bool drawn = false;
	try {
		const std::optional<VkSemaphore> overlayDone =
			swapchainIt->second->Draw(*drawData, present.Queue().queue, present.Queue().familyIndex,
									  present.ImageIndexAt(0), present.WaitSemaphores());
		if (overlayDone) {
			// The overlay submit consumed the application's semaphores; the present now waits on the overlay.
			const std::array<VkSemaphore, 1> waits{*overlayDone};
			present.ReplaceWaitSemaphores(waits);
			drawn = true;
			drawnFrame_ = drawData;
			drawnSerial_ = target.serial;
			drawnSwapchain_ = swapchain;
			if (!loggedFirstDraw_) {
				loggedFirstDraw_ = true;
				ifr::Log(log::Level::Info, "overlay: first frame drawn on swapchain 0x{:x} (queue family {})",
						 reinterpret_cast<uint64_t>(swapchain), present.Queue().familyIndex);
			}
		}
	} catch (const std::exception& e) {
		swapchains_.erase(swapchainIt);
		swapchainContexts_.erase(swapchain);
		ifr::Log(log::Level::Error, "overlay disabled for swapchain 0x{:x} after draw failure: {}",
				 reinterpret_cast<uint64_t>(swapchain), e.what());
	}
	session_.FrameDone(target.serial, drawn);
}

bool VulkanOverlayAdapter::MutatePresentRenderAugmentation(const vlay::PresentContext& present,
														   const vlay::AugmentationTarget& target)
{
	const std::lock_guard lock(mutex_);
	if (drawnFrame_ == nullptr || present.SwapchainCount() == 0 || present.SwapchainAt(0) != drawnSwapchain_ ||
		present.TargetAt(0).serial != drawnSerial_) {
		return false;
	}
	const auto swapchainIt = swapchains_.find(drawnSwapchain_);
	if (swapchainIt == swapchains_.end()) {
		return false;
	}
	try {
		return swapchainIt->second->DrawAugmentation(*drawnFrame_, present.Queue().queue, present.Queue().familyIndex,
													 target);
	} catch (const std::exception& e) {
		ifr::Log(log::Level::Warn, "overlay: augmentation draw failed on swapchain 0x{:x}: {}",
				 reinterpret_cast<uint64_t>(drawnSwapchain_), e.what());
		return false;
	}
}

namespace {
/// Builds the overlay adapter; overlay is always installed when its token is requested.
std::unique_ptr<vlay::IVulkanAdapter> CreateOverlayAdapter_(vlay::ModuleInstallContext& context)
{
	return std::make_unique<VulkanOverlayAdapter>(context.runtime.Services());
}

/// Overlay is in hook order after present (100) and before inspection (400).
const vlay::VulkanModuleRegistrar kOverlayRegistrar{vlay::VulkanModuleInfo{
	.token = ifr::kOverlayModule,
	.order = 300,
	.create = &CreateOverlayAdapter_,
}};
} // namespace
} // namespace pmon::lin::ovl::vk
