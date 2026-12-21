// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlaySession.h>

#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerContexts.h>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace pmon::lin::ovl::vk {
class DeviceOverlay;
class SwapchainOverlay;

/** Vulkan adapter of the overlay module: owns the API-agnostic overlay session and draws its UI frame into the
 * application's swapchain images inside vkQueuePresentKHR. Its GPU work waits on the application's render-complete
 * semaphores, and the downstream present waits on the overlay's semaphore instead. The session decides whether and what
 * to draw; this adapter owns the DeviceOverlay/SwapchainOverlay renderers, built on the first drawn present so
 * processes that never draw pay only the swapchain usage flag. All hooks serialize on one mutex. */
class VulkanOverlayAdapter : public vlay::IVulkanAdapter
{
public:
	/// Adapter over a new overlay session on `services` (which outlive it).
	explicit VulkanOverlayAdapter(ifr::ModuleServices& services);
	/// Intentionally leaks GPU objects still alive at process exit (see definition).
	~VulkanOverlayAdapter() override;
	VulkanOverlayAdapter(const VulkanOverlayAdapter&) = delete;
	VulkanOverlayAdapter& operator=(const VulkanOverlayAdapter&) = delete;

	[[nodiscard]] std::string Name() const override;
	/// Subscribes device and swapchain teardown, the swapchain usage edit, the After observer of swapchain creation,
	/// MutatePresentAugment, and MutatePresentRenderAugmentation.
	void Subscribe(vlay::HookSet& hooks) override;
	/// Records the device as overlay-capable; resources are built when first drawn. Devices without a known
	/// parent instance are declined (no usage edit, no overlay).
	void LifecycleDeviceCreated(const vlay::DeviceContext& device) override;
	/// Drops the device's overlay resources (and any swapchain overlay the application leaked).
	void LifecycleDeviceDestroying(const vlay::DeviceContext& device) override;
	/// Adds COLOR_ATTACHMENT usage so the overlay can render into the images (protected swapchains skipped).
	void MutateSwapchainCreateInfo(const vlay::DeviceContext& device, vlay::SwapchainCreateEdit& edit) override;
	/// Waits for and destroys the swapchain renderer.
	void LifecycleSwapchainDestroying(const vlay::DeviceContext& device,
									  const vlay::SwapchainContext& swapchain) override;
	/// Runs one session UI frame for the first swapchain of the batch, draws it, and swaps the wait semaphores.
	void MutatePresentAugment(vlay::PresentContext& present) override;
	/// Draws the UI frame MutatePresentAugment drew for this present into the requested offscreen target as well.
	bool MutatePresentRenderAugmentation(const vlay::PresentContext& present,
										 const vlay::AugmentationTarget& target) override;
private:
	/// After vkCreateSwapchainKHR: records an eligible swapchain (the facet, on success only); its renderer is built
	/// when first drawn.
	void SwapchainCreated_(const vlay::ObserveContext& ctx, VkResult result);
	/// Serializes every hook (maps, per-swapchain GPU resources, session frame calls). Held across downstream
	/// Vulkan calls by design: those go to the next layer and cannot re-enter this adapter.
	std::mutex mutex_;
	/// API-agnostic overlay state and UI.
	OverlaySession session_;
	/// Overlay-capable devices (dispatch loaded lazily) keyed by device handle.
	std::unordered_map<VkDevice, vlay::DeviceContext> deviceContexts_;
	/// Eligible swapchains (non-protected, color attachment usage) keyed by swapchain handle.
	std::unordered_map<VkSwapchainKHR, vlay::SwapchainContext> swapchainContexts_;
	/// Built device-level renderer resources keyed by device handle.
	std::unordered_map<VkDevice, std::unique_ptr<DeviceOverlay>> devices_;
	/// Built swapchain renderers keyed by swapchain handle; declared after `devices_` so they are destroyed first.
	std::unordered_map<VkSwapchainKHR, std::unique_ptr<SwapchainOverlay>> swapchains_;
	/// Frame MutatePresentAugment last drew (owned by the session's UI context, valid until its next frame); null once
	/// the session renders again.
	const struct ImDrawData* drawnFrame_ = nullptr;
	/// Present serial `drawnFrame_` was drawn for.
	uint64_t drawnSerial_ = 0;
	/// Swapchain `drawnFrame_` was drawn on.
	VkSwapchainKHR drawnSwapchain_ = VK_NULL_HANDLE;
	/// Set once a non-graphics present queue was logged.
	bool loggedNonGraphicsQueue_ = false;
	/// Set once the first overlay frame was submitted.
	bool loggedFirstDraw_ = false;
};
} // namespace pmon::lin::ovl::vk
