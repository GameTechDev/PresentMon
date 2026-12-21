// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/Inspection.h>
#include <InjectedFramework/ModuleServices.h>

#include <VulkanLayerCore/AdapterVulkan.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerContexts.h>

#include <Ipc/Inspection.h>
#include <Ipc/OwnedFd.h>

#include <vulkan/vulkan_core.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pmon::lin::insp::vk {
/** Vulkan half of the inspection module: captures the pixels of the present an inspection request is armed at,
 * for the batch's first swapchain. Target pixels are copied at TargetComplete (before any augmentation); the
 * overlay-only image comes from an offscreen target cleared to transparent that augmenting adapters draw into; the
 * composed image is copied at Composed (what is presented). Copies chain on the present's wait semaphores, so the
 * application thread never waits; a bounded pool of captures is in flight at a time. A later present polls their
 * fences and hands finished ones to a readback thread, which copies the pixels into sealed memfds and sends them
 * (creating and filling a memfd costs milliseconds; presents never pay for it). Staging buffers and offscreen
 * targets are kept for reuse, so only the first capture allocates.
 *
 * Composed-only inspection (the inspection port's ComposedOnly) has no target stage: TargetComplete is not subscribed,
 * requests arm and capture at Composed, and the only copy is the presented image, into one staging buffer per capture
 * (no offscreen target). Requests that need the swapchain or overlay pixels start at TargetComplete instead, so a
 * present with no target-stage request records nothing before Composed.
 *
 * Swapchains get TRANSFER_SRC usage only because this adapter is composed (the recorder enables the module for the
 * pixel capability before the application creates its swapchains). Protected swapchains are refused. All hooks
 * serialize on one mutex; recorder records are sent after it is released. The readback thread never takes it.
 * Presents are counted for semaphore retirement only while a capture is in flight or a retired semaphore is pending
 * (`pending_`), so an idle present returns before taking the mutex. */
class VulkanInspectionAdapter final : public vlay::IVulkanAdapter
{
public:
	/// Captures in flight per device at most; a request armed while the pool is full reports the surfaces
	/// unavailable.
	static constexpr std::size_t kMaxCapturesInFlight = 2;

	/// Adapter answering `services`' inspection port (which outlives it).
	explicit VulkanInspectionAdapter(ifr::ModuleServices& services);
	/// Releases still-alive GPU objects without Vulkan calls (process exit; see VulkanOverlayAdapter).
	~VulkanInspectionAdapter() override;
	VulkanInspectionAdapter(const VulkanInspectionAdapter&) = delete;
	VulkanInspectionAdapter& operator=(const VulkanInspectionAdapter&) = delete;

	[[nodiscard]] std::string Name() const override;
	/// Subscribes device and swapchain teardown, the swapchain usage edit, the After observer of swapchain creation,
	/// TargetComplete (not when composed-only), and Composed.
	void Subscribe(vlay::HookSet& hooks) override;
	/// Records the device (dispatch is loaded on the first capture).
	void LifecycleDeviceCreated(const vlay::DeviceContext& device) override;
	/// Waits (bounded) for the device's captures, then destroys its resources.
	void LifecycleDeviceDestroying(const vlay::DeviceContext& device) override;
	/// Adds TRANSFER_SRC usage (protected swapchains skipped).
	void MutateSwapchainCreateInfo(const vlay::DeviceContext& device, vlay::SwapchainCreateEdit& edit) override;
	/// Finishes (bounded wait) captures of the swapchain, then forgets it.
	void LifecycleSwapchainDestroying(const vlay::DeviceContext& device,
									  const vlay::SwapchainContext& swapchain) override;
	/// Delivers finished captures; on an armed present copies the target image and requests the offscreen target.
	void MutatePresentTargetComplete(vlay::PresentContext& present) override;
	/// Starts composed-only requests armed at this present, copies the offscreen and composed images of the captures
	/// waiting for it, and counts presents when composed-only.
	void MutatePresentComposed(vlay::PresentContext& present) override;
private:
	/// After vkCreateSwapchainKHR: records a capturable swapchain (the facet, on success only).
	void SwapchainCreated_(const vlay::ObserveContext& ctx, VkResult result);
	/// One captured image waiting for its readback.
	struct Image_
	{
		/// Section the image answers.
		ipc::InspectSection section = ipc::InspectSection::SurfaceSwapchain;
		/// Host-visible copy destination.
		vlay::HostBuffer staging{};
		/// Overlay section: augmenting adapters rendered into the offscreen target.
		bool augmented = false;
	};
	/// Transparent offscreen image of an overlay-only capture.
	struct Offscreen_
	{
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		/// Image format and extent (reuse requires both to match).
		VkFormat format = VK_FORMAT_UNDEFINED;
		VkExtent2D extent{};
	};
	/// GPU work and results of one armed present.
	struct Capture_
	{
		/// Request the capture answers.
		ifr::ArmedInspection armed{};
		/// Captured swapchain facts.
		VkSwapchainKHR swapchain = VK_NULL_HANDLE;
		VkImage swapchainImage = VK_NULL_HANDLE;
		VkFormat format = VK_FORMAT_UNDEFINED;
		VkExtent2D extent{};
		ipc::PixelLayout layout = ipc::PixelLayout::Bgra8;
		/// Primary command buffers of the TargetComplete and Composed submissions.
		VkCommandBuffer targetCommands = VK_NULL_HANDLE;
		VkCommandBuffer composedCommands = VK_NULL_HANDLE;
		/// Signaled by the submissions that replaced the present's wait set (null when not created).
		VkSemaphore targetDone = VK_NULL_HANDLE;
		VkSemaphore composedDone = VK_NULL_HANDLE;
		/// Signaled by the capture's last submission (covers every earlier one on the queue).
		VkFence fence = VK_NULL_HANDLE;
		/// Signaled by the TargetComplete submission when a composed stage follows it (null otherwise). Lets an
		/// abandoned capture be retired by waiting on the GPU work it has, without submitting anything on its behalf.
		VkFence targetFence = VK_NULL_HANDLE;
		/// Overlay section target.
		Offscreen_ offscreen{};
		/// Images to read back once `fence` signaled.
		std::vector<Image_> images{};
		/// Requested sections that could not be captured, and why.
		std::vector<std::pair<ipc::InspectSection, std::string>> failures{};
		/// Queue the capture submits on.
		VkQueue queue = VK_NULL_HANDLE;
		/// True once the submission carrying `fence` went out (the composed stage, or the target stage alone).
		bool submitted = false;
		/// True once the TargetComplete submission went out; its work is covered by `targetFence` until `submitted`.
		bool targetSubmitted = false;
		/// True once handed to the readback thread, which reads `images` and `failures` until `readDone`.
		bool reading = false;
		/// Set by the readback thread when it sent the capture; guarded by `readbackMutex_`.
		bool readDone = false;
	};
	/// Semaphore a downstream present waited on, kept until that swapchain presented enough times since (a present's
	/// semaphore wait has no fence; later presents of the same swapchain bound it).
	struct RetiredSemaphore_
	{
		VkSemaphore semaphore = VK_NULL_HANDLE;
		/// Swapchain whose present waited on `semaphore`.
		VkSwapchainKHR swapchain = VK_NULL_HANDLE;
		/// Present count of `swapchain` at which `semaphore` may be destroyed.
		uint64_t destroyAtPresent = 0;
	};
	/// Per-device state.
	struct Device_
	{
		/// Core device snapshot.
		vlay::DeviceContext context{};
		/// Verified downstream dispatch; loaded on the first capture.
		std::optional<vlay::DeviceDispatch> dispatch{};
		/// Queue family `commandPool` belongs to.
		uint32_t poolFamily = 0;
		/// Command pool of the present queue family; created on the first capture.
		VkCommandPool commandPool = VK_NULL_HANDLE;
		/// Captures recorded or in flight.
		std::vector<std::unique_ptr<Capture_>> captures{};
		/// Semaphores the downstream presents waited on, awaiting destruction.
		std::vector<RetiredSemaphore_> retiredSemaphores{};
		/// Presents seen per swapchain of this device (drives `retiredSemaphores`); erased with the swapchain.
		std::unordered_map<VkSwapchainKHR, uint64_t> presentsBySwapchain{};
		/// Staging buffers and offscreen targets of finished captures, kept for later ones (bounded).
		std::vector<vlay::HostBuffer> idleStaging{};
		std::vector<Offscreen_> idleOffscreens{};
	};
	/// A recorder record to send once the mutex is released.
	struct Outgoing_
	{
		/// Request the record answers.
		ifr::ArmedInspection armed{};
		/// Surface header (when `fd` is valid) or the unavailable section.
		ipc::InspectSurface surface{};
		/// Sealed memfd with the pixels; invalid for an unavailable section.
		ipc::OwnedFd fd{};
		/// Unavailability reason (empty for pixels).
		std::string reason{};
	};

	/// Starts capturing `armed` at `present`: the target stage when it needs swapchain or overlay pixels, else the
	/// composed stage alone. Returns why its surfaces are unavailable, or empty. Caller holds `mutex_`.
	[[nodiscard]] std::string StartCapture_(Device_& device, const ifr::ArmedInspection& armed,
											vlay::PresentContext& present);
	/// Loads the device dispatch and the present family's command pool; throws on failure. Caller holds `mutex_`.
	const vlay::DeviceDispatch& PrepareDevice_(Device_& device, uint32_t queueFamily);
	/// Allocates the command buffers of `capture` (two with a target stage, one otherwise) and its fence; throws on
	/// failure. Caller holds `mutex_`.
	static void AllocateCapture_(Device_& device, Capture_& capture, bool targetStage);
	/// Records the target copy and the offscreen clear of `capture`, submits them on `present`'s queue, and
	/// requests the augmentation target. Caller holds `mutex_`.
	void RecordTargetStage_(Device_& device, Capture_& capture, vlay::PresentContext& present);
	/// Records and submits the offscreen and composed copies of `capture`. Caller holds `mutex_`.
	void RecordComposedStage_(Device_& device, Capture_& capture, vlay::PresentContext& present);
	/// Counts `present` against each of its swapchains (drives semaphore retirement). Caller holds `mutex_`.
	static void CountPresents_(Device_& device, vlay::PresentContext& present);
	/// Sets `pending_` to the captures and retired semaphores of every device. Caller holds `mutex_`.
	void RefreshPending_();
	/// Fills the empty `staging` with an idle buffer of at least `bytes`, or a new one; throws on failure (what
	/// was created stays in `staging`). Caller holds `mutex_`.
	static void TakeStaging_(Device_& device, vlay::HostBuffer& staging, VkDeviceSize bytes);
	/// Moves `staging` into the idle pool, or destroys it when the pool is full or it is incomplete. The pool holds one
	/// staging buffer per in-flight capture when composed-only, and one per surface section otherwise.
	void RecycleStaging_(Device_& device, vlay::HostBuffer& staging) const;
	/// Fills the empty `offscreen` with an idle target of `format` / `extent`, or a new one; throws on failure
	/// (what was created stays in `offscreen`). Caller holds `mutex_`.
	static void TakeOffscreen_(Device_& device, Offscreen_& offscreen, VkFormat format, VkExtent2D extent);
	/// Destroys `offscreen` (null-safe) and resets it.
	static void DestroyOffscreen_(const vlay::DeviceDispatch& d, Offscreen_& offscreen);
	/// Which unfinished captures a CollectFinished_ pass may settle, meaning treat as finished without the composed
	/// stage they are still waiting for.
	struct Settle_
	{
		/// True when no present in scope can still reach its composed stage (device or swapchain teardown).
		bool presentsDone = false;
		/// Only captures of this swapchain are collected; null collects every swapchain.
		VkSwapchainKHR swapchain = VK_NULL_HANDLE;
		/// Surface of the present that started, or 0 for none; captures of earlier serials on it are settled.
		uint64_t surface = 0;
		/// Serial of the present that started on `surface`.
		uint64_t serial = 0;
	};
	/// Releases the captures the readback thread sent, hands newly finished captures of `device` to it (waiting up
	/// to `waitNs`), and moves the records of settled failures into `out`. An unsubmitted capture is left alone until
	/// `settle` says its composed stage can no longer arrive: that stage runs on its own present, which may be on
	/// another thread. Caller holds `mutex_`.
	void CollectFinished_(Device_& device, std::vector<Outgoing_>& out, uint64_t waitNs, const Settle_& settle);
	/// Returns the staging buffers and offscreen target of `capture` to the idle pools and destroys its other
	/// Vulkan objects (null-safe). Caller holds `mutex_`.
	void ReleaseCapture_(Device_& device, Capture_& capture);
	/// Destroys the idle pools of `device`. Caller holds `mutex_`.
	static void DestroyIdle_(Device_& device);
	/// Queues `capture` (fence signaled) for readback, starting the thread on first use; returns why it could not
	/// be queued, or empty. Caller holds `mutex_`.
	[[nodiscard]] std::string QueueReadback_(const vlay::DeviceDispatch& dispatch, Capture_& capture);
	/// Waits up to `waitNs` until the readback thread finished every reading capture of `device`; false on
	/// timeout. Caller holds `mutex_`.
	bool WaitForReadbacks_(const Device_& device, uint64_t waitNs);
	/// Readback thread body: copies each queued capture into memfds and sends it.
	void ReadbackLoop_();
	/// Reads back and sends every image and failure of `capture` (readback thread).
	void ReadBack_(const vlay::DeviceDispatch& dispatch, const Capture_& capture);
	/// Destroys retired semaphores whose swapchain presented past their bound or no longer exists (all when `all`).
	/// Caller holds `mutex_`.
	static void DestroyRetiredSemaphores_(Device_& device, bool all);
	/// Sends `out` through the inspection port; caller does not hold `mutex_`.
	void Send_(std::vector<Outgoing_>& out);

	/// Inspection port of the module.
	ifr::InspectionPort& port_;
	/// Composed-only mode (see ifr::InspectionPort::ComposedOnly): no TargetComplete subscription.
	const bool composedOnly_;
	/// Captures in flight plus retired semaphores awaiting destruction, over all devices. Read without `mutex_` by the
	/// hooks' fast path; updated under `mutex_` (RefreshPending_).
	std::atomic<uint32_t> pending_{0};
	/// Serializes every hook.
	std::mutex mutex_;
	/// Known devices keyed by handle.
	std::unordered_map<VkDevice, Device_> devices_;
	/// Capturable swapchains keyed by handle.
	std::unordered_map<VkSwapchainKHR, vlay::SwapchainContext> swapchains_;
	/// Offscreen target ids handed out (AugmentationTarget::id).
	uint64_t lastTargetId_ = 0;

	/// One capture whose fence signaled, waiting for the readback thread.
	struct ReadbackJob_
	{
		/// Dispatch of the capture's device (a copy: a teardown that times out leaks the capture, not this).
		vlay::DeviceDispatch dispatch{};
		/// Capture to read; alive until the thread sets its `readDone`.
		Capture_* capture = nullptr;
	};
	/// Guards the readback queue, `readbackStop_`, and every `Capture_::readDone`; never held while sending.
	std::mutex readbackMutex_;
	/// Signaled when a job is queued or the thread must stop.
	std::condition_variable readbackWake_;
	/// Signaled when the thread sent a capture.
	std::condition_variable readbackIdle_;
	/// Captures waiting for the thread (at most kMaxCapturesInFlight per device).
	std::deque<ReadbackJob_> readbackJobs_;
	/// Set by the destructor: drain the queue, then exit.
	bool readbackStop_ = false;
	/// Lazily started readback thread, and the process it was started in (a forked child starts its own).
	std::thread readbackThread_;
	pid_t readbackPid_ = 0;
};
} // namespace pmon::lin::insp::vk
