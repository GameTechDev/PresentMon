// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanInspectionAdapter.h"

#include <InjectedFramework/Framework.h>
#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Log.h>
#include <VulkanLayerCore/ModuleRegistry.h>
#include <VulkanLayerCore/PresentContext.h>

#include <Ipc/Wire.h>

#include <CommonUtilities/log/LogLevel.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

// Downstream device entry points the capture uses (verified non-null when a device is first captured).
#define PMON_INSP_DEVICE_FUNCTIONS(X)                                                                                  \
	X(AllocateCommandBuffers)                                                                                          \
	X(AllocateMemory)                                                                                                  \
	X(BeginCommandBuffer)                                                                                              \
	X(BindBufferMemory)                                                                                                \
	X(BindImageMemory)                                                                                                 \
	X(CmdClearColorImage)                                                                                              \
	X(CmdCopyImageToBuffer)                                                                                            \
	X(CmdPipelineBarrier)                                                                                              \
	X(CreateBuffer)                                                                                                    \
	X(CreateCommandPool)                                                                                               \
	X(CreateFence)                                                                                                     \
	X(CreateImage)                                                                                                     \
	X(CreateImageView)                                                                                                 \
	X(CreateSemaphore)                                                                                                 \
	X(DestroyBuffer)                                                                                                   \
	X(DestroyCommandPool)                                                                                              \
	X(DestroyFence)                                                                                                    \
	X(DestroyImage)                                                                                                    \
	X(DestroyImageView)                                                                                                \
	X(DestroySemaphore)                                                                                                \
	X(EndCommandBuffer)                                                                                                \
	X(FreeCommandBuffers)                                                                                              \
	X(FreeMemory)                                                                                                      \
	X(GetBufferMemoryRequirements)                                                                                     \
	X(GetFenceStatus)                                                                                                  \
	X(GetImageMemoryRequirements)                                                                                      \
	X(InvalidateMappedMemoryRanges)                                                                                    \
	X(MapMemory)                                                                                                       \
	X(QueueSubmit)                                                                                                     \
	X(UnmapMemory)                                                                                                     \
	X(WaitForFences)

namespace pmon::lin::insp::vk {
using namespace util;
using vlay::CheckVk;
using vlay::DeviceDispatch;

namespace {
/// Presents of the same swapchain after which a semaphore its downstream present waited on is destroyed.
constexpr uint64_t kRetirePresents_ = 8;
/// Bound of teardown waits for in-flight captures.
constexpr uint64_t kTeardownWaitNs_ = 1'000'000'000;
/// Single-mip, single-layer color subresource.
constexpr VkImageSubresourceRange kColorRange_{
	.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	.baseMipLevel = 0,
	.levelCount = 1,
	.baseArrayLayer = 0,
	.layerCount = 1,
};
/// Surface sections in the order captures report them.
constexpr std::array kSurfaceSections_{ipc::InspectSection::SurfaceSwapchain, ipc::InspectSection::SurfaceOverlay,
									   ipc::InspectSection::SurfaceComposed};

/// True when `armed` needs the target stage: the swapchain or overlay pixels, which are copied before augmentation or
/// from the offscreen target. Other surface requests (composed only) start at Composed.
bool NeedsTargetStage_(const ifr::ArmedInspection& armed)
{
	return armed.Wants(ipc::InspectSection::SurfaceSwapchain) || armed.Wants(ipc::InspectSection::SurfaceOverlay);
}

/// Wire layout of a capturable 32-bit swapchain format; empty for every other format.
std::optional<ipc::PixelLayout> LayoutFor_(const VkFormat format)
{
	switch (format) {
	case VK_FORMAT_B8G8R8A8_UNORM:
	case VK_FORMAT_B8G8R8A8_SRGB:
		return ipc::PixelLayout::Bgra8;
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
	case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
		return ipc::PixelLayout::Rgba8;
	case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
		return ipc::PixelLayout::Rgb10A2;
	case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
		return ipc::PixelLayout::Bgr10A2;
	default:
		return std::nullopt;
	}
}

/// Bytes of one tightly packed 32-bit image of `extent`.
VkDeviceSize ImageBytes_(const VkExtent2D extent) { return (VkDeviceSize)extent.width * extent.height * 4; }

/// Layout transition of `image` with full execution and memory scopes on both sides.
void Transition_(const DeviceDispatch& d, const VkCommandBuffer cmd, const VkImage image, const VkImageLayout from,
				 const VkImageLayout to, const VkAccessFlags srcAccess, const VkAccessFlags dstAccess)
{
	const VkImageMemoryBarrier barrier{
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.pNext = nullptr,
		.srcAccessMask = srcAccess,
		.dstAccessMask = dstAccess,
		.oldLayout = from,
		.newLayout = to,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image,
		.subresourceRange = kColorRange_,
	};
	d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
						 nullptr, 1, &barrier);
}

/// Copies `image` (in TRANSFER_SRC_OPTIMAL) of `extent` into `staging`, tightly packed.
void CopyToStaging_(const DeviceDispatch& d, const VkCommandBuffer cmd, const VkImage image, const VkExtent2D extent,
					const vlay::HostBuffer& staging)
{
	const VkBufferImageCopy region{
		.bufferOffset = 0,
		.bufferRowLength = 0,
		.bufferImageHeight = 0,
		.imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
							 .mipLevel = 0,
							 .baseArrayLayer = 0,
							 .layerCount = 1},
		.imageOffset = {.x = 0, .y = 0, .z = 0},
		.imageExtent = {.width = extent.width, .height = extent.height, .depth = 1},
	};
	d.CmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &region);
}

/// Copies the presentable `image` (handed over in PRESENT_SRC_KHR and returned in it) into `staging`.
void CopyPresentable_(const DeviceDispatch& d, const VkCommandBuffer cmd, const VkImage image, const VkExtent2D extent,
					  const vlay::HostBuffer& staging)
{
	Transition_(d, cmd, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
	CopyToStaging_(d, cmd, image, extent, staging);
	Transition_(d, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
				VK_ACCESS_TRANSFER_READ_BIT, 0);
}

/// Makes every earlier transfer write on the queue visible to recorder reads after the capture fence.
void HostReadBarrier_(const DeviceDispatch& d, const VkCommandBuffer cmd)
{
	const VkMemoryBarrier barrier{
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.pNext = nullptr,
		.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_HOST_READ_BIT,
	};
	d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0,
						 nullptr);
}

/// Begins `cmd` for one submission.
void Begin_(const DeviceDispatch& d, const VkCommandBuffer cmd)
{
	const VkCommandBufferBeginInfo beginInfo{
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.pNext = nullptr,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
		.pInheritanceInfo = nullptr,
	};
	CheckVk(d.BeginCommandBuffer(cmd, &beginInfo), "vkBeginCommandBuffer(inspection)");
}

/// Submits `cmd` on `queue` waiting on `waits` (any stage), signaling `signal` (when set) and `fence`.
void Submit_(const DeviceDispatch& d, const VkQueue queue, const VkCommandBuffer cmd,
			 const std::span<const VkSemaphore> waits, const VkSemaphore signal, const VkFence fence)
{
	const std::vector<VkPipelineStageFlags> stages(waits.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
	const VkSubmitInfo submitInfo{
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.pNext = nullptr,
		.waitSemaphoreCount = (uint32_t)waits.size(),
		.pWaitSemaphores = waits.data(),
		.pWaitDstStageMask = stages.data(),
		.commandBufferCount = 1,
		.pCommandBuffers = &cmd,
		.signalSemaphoreCount = signal != VK_NULL_HANDLE ? 1u : 0u,
		.pSignalSemaphores = &signal,
	};
	CheckVk(d.QueueSubmit(queue, 1, &submitInfo, fence), "vkQueueSubmit(inspection)");
}

/// New binary semaphore.
VkSemaphore CreateSemaphore_(const DeviceDispatch& d)
{
	const VkSemaphoreCreateInfo info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = nullptr, .flags = 0};
	VkSemaphore semaphore = VK_NULL_HANDLE;
	CheckVk(d.CreateSemaphore(d.device, &info, nullptr, &semaphore), "vkCreateSemaphore(inspection)");
	return semaphore;
}

/// Copies the finished `staging` contents into a new sealed memfd of `bytes` bytes.
ipc::OwnedFd ReadbackToMemfd_(const DeviceDispatch& d, const vlay::HostBuffer& staging, const std::size_t bytes)
{
	ipc::OwnedFd fd(memfd_create("pmon-inspect", MFD_CLOEXEC | MFD_ALLOW_SEALING));
	if (!fd.Valid()) {
		throw std::system_error(errno, std::generic_category(), "memfd_create");
	}
	if (ftruncate(fd.Get(), (off_t)bytes) != 0) {
		throw std::system_error(errno, std::generic_category(), "ftruncate(memfd)");
	}
	void* const mapped = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd.Get(), 0);
	if (mapped == MAP_FAILED) {
		throw std::system_error(errno, std::generic_category(), "mmap(memfd)");
	}
	try {
		vlay::ReadHostBuffer(d, staging, std::span(static_cast<std::byte*>(mapped), bytes));
	} catch (...) {
		(void)munmap(mapped, bytes);
		throw;
	}
	(void)munmap(mapped, bytes);
	if (fcntl(fd.Get(), F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL) != 0) {
		throw std::system_error(errno, std::generic_category(), "F_ADD_SEALS(memfd)");
	}
	return fd;
}
} // namespace

VulkanInspectionAdapter::VulkanInspectionAdapter(ifr::ModuleServices& services)
	: port_(services.Inspection())
	, composedOnly_(port_.ComposedOnly())
{}

VulkanInspectionAdapter::~VulkanInspectionAdapter()
{
	{
		const std::lock_guard lock(readbackMutex_);
		readbackStop_ = true;
	}
	readbackWake_.notify_all();
	if (readbackThread_.joinable()) {
		if (readbackPid_ == getpid()) {
			readbackThread_.join();
		} else {
			readbackThread_.detach();
		}
	}
	// Destroyed during process exit, possibly after the driver tore devices down: release without Vulkan calls.
	for (auto& entry : devices_) {
		for (std::unique_ptr<Capture_>& capture : entry.second.captures) {
			(void)capture.release();
		}
	}
}

std::string VulkanInspectionAdapter::Name() const { return "inspection"; }

void VulkanInspectionAdapter::Subscribe(vlay::HookSet& hooks)
{
	using F = vlay::IVulkanAdapter;
	using D = VkuDeviceDispatchTable;
	hooks.Subscribe<&F::LifecycleDeviceCreated>();
	hooks.Subscribe<&F::LifecycleDeviceDestroying>();
	hooks.Subscribe<&F::MutateSwapchainCreateInfo>();
	hooks.After<&D::CreateSwapchainKHR>(
		[this](const vlay::ObserveContext& ctx, const VkResult result, auto&&...) { SwapchainCreated_(ctx, result); });
	hooks.Subscribe<&F::LifecycleSwapchainDestroying>();
	if (!composedOnly_) {
		hooks.Subscribe<&F::MutatePresentTargetComplete>();
	}
	hooks.Subscribe<&F::MutatePresentComposed>();
}

void VulkanInspectionAdapter::LifecycleDeviceCreated(const vlay::DeviceContext& device)
{
	const std::lock_guard lock(mutex_);
	devices_.insert_or_assign(device.device, Device_{.context = device});
}

void VulkanInspectionAdapter::LifecycleDeviceDestroying(const vlay::DeviceContext& device)
{
	std::vector<Outgoing_> out;
	{
		const std::lock_guard lock(mutex_);
		const auto deviceIt = devices_.find(device.device);
		if (deviceIt == devices_.end()) {
			return;
		}
		Device_& state = deviceIt->second;
		if (state.dispatch) {
			// The application destroys the device only after its presents completed.
			CollectFinished_(state, out, kTeardownWaitNs_, Settle_{.presentsDone = true});
			if (WaitForReadbacks_(state, kTeardownWaitNs_)) {
				CollectFinished_(state, out, 0, Settle_{.presentsDone = true});
			}
			for (std::unique_ptr<Capture_>& capture : state.captures) {
				// Still read back at teardown: the thread holds it, so it is leaked with its objects.
				ifr::Log(log::Level::Warn, "inspection: readback of request {} still running at teardown; leaked",
						 capture->armed.requestId);
				(void)capture.release();
			}
			DestroyIdle_(state);
			DestroyRetiredSemaphores_(state, true);
			if (state.commandPool != VK_NULL_HANDLE) {
				state.dispatch->DestroyCommandPool(state.dispatch->device, state.commandPool, nullptr);
			}
		}
		std::erase_if(swapchains_, [&](const auto& entry) { return entry.second.device == device.device; });
		devices_.erase(deviceIt);
		RefreshPending_();
	}
	Send_(out);
}

void VulkanInspectionAdapter::MutateSwapchainCreateInfo(const vlay::DeviceContext&, vlay::SwapchainCreateEdit& edit)
{
	if ((edit.Info().flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) != 0) {
		return;
	}
	// A refusal (surface lacks the usage) is logged by the core; the create observer then skips the swapchain.
	(void)edit.AddUsage(VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
}

void VulkanInspectionAdapter::SwapchainCreated_(const vlay::ObserveContext& ctx, const VkResult result)
{
	const vlay::SwapchainContext* swapchainFacet = ctx.Swapchain();
	// Only a created swapchain the core recorded is capturable; a failed create never made one.
	if (result != VK_SUCCESS || swapchainFacet == nullptr) {
		return;
	}
	const vlay::SwapchainContext& swapchain = *swapchainFacet;
	const bool capturable = (swapchain.createFlags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) == 0 &&
							(swapchain.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0 && !swapchain.images.empty();
	{
		const std::lock_guard lock(mutex_);
		if (!capturable || !devices_.contains(ctx.Device())) {
			return;
		}
		swapchains_.insert_or_assign(swapchain.swapchain, swapchain);
	}
	ifr::Log(log::Level::Debug, "inspection: swapchain 0x{:x} capturable (format {})",
			 reinterpret_cast<uint64_t>(swapchain.swapchain), (int)swapchain.format);
}

void VulkanInspectionAdapter::LifecycleSwapchainDestroying(const vlay::DeviceContext& device,
														   const vlay::SwapchainContext& swapchain)
{
	std::vector<Outgoing_> out;
	{
		const std::lock_guard lock(mutex_);
		swapchains_.erase(swapchain.swapchain);
		const auto deviceIt = devices_.find(device.device);
		if (deviceIt != devices_.end()) {
			Device_& state = deviceIt->second;
			if (state.dispatch) {
				CollectFinished_(state, out, kTeardownWaitNs_,
								 Settle_{.presentsDone = true, .swapchain = swapchain.swapchain});
			}
			// The application destroys a swapchain only after its presents completed, so the semaphores they
			// waited on can go now (forgetting the counter makes them eligible).
			state.presentsBySwapchain.erase(swapchain.swapchain);
			if (state.dispatch) {
				DestroyRetiredSemaphores_(state, false);
			}
		}
		RefreshPending_();
	}
	Send_(out);
}

void VulkanInspectionAdapter::MutatePresentTargetComplete(vlay::PresentContext& present)
{
	std::optional<ifr::ArmedInspection> armed;
	// Earlier presents of this surface are complete once this one starts, so their unsubmitted captures can settle.
	Settle_ settle{};
	if (present.SwapchainCount() > 0) {
		const vlay::PresentTarget target = present.TargetAt(0);
		settle = Settle_{.surface = target.surfaceId, .serial = target.serial};
		armed = port_.ArmedAt(target.surfaceId, target.serial);
		// Composed-only requests start at Composed, so this hook takes only the target-stage ones.
		if (armed && !NeedsTargetStage_(*armed)) {
			armed.reset();
		}
	}
	// Fast path: nothing armed here and nothing in flight, so there is no state to update.
	if (!armed && pending_.load(std::memory_order_acquire) == 0) {
		return;
	}

	std::vector<Outgoing_> out;
	{
		const std::lock_guard lock(mutex_);
		const auto deviceIt = devices_.find(present.Device().device);
		if (deviceIt == devices_.end()) {
			return;
		}
		Device_& device = deviceIt->second;
		CountPresents_(device, present);
		if (device.dispatch) {
			CollectFinished_(device, out, 0, settle);
			DestroyRetiredSemaphores_(device, false);
		}

		if (armed) {
			if (const std::string unavailable = StartCapture_(device, *armed, present); !unavailable.empty()) {
				for (const ipc::InspectSection section : kSurfaceSections_) {
					if (armed->Wants(section)) {
						out.push_back(
							Outgoing_{.armed = *armed, .surface = {.section = section}, .reason = unavailable});
					}
				}
			}
		}
		RefreshPending_();
	}
	Send_(out);
}

void VulkanInspectionAdapter::MutatePresentComposed(vlay::PresentContext& present)
{
	if (present.SwapchainCount() == 0) {
		return;
	}
	const vlay::PresentTarget target = present.TargetAt(0);
	// Composed-only requests are armed here (housekeeping arms before this hook), so they start here. Target-stage
	// requests started at TargetComplete; this hook only records their composed stage below.
	std::optional<ifr::ArmedInspection> armed = port_.ArmedAt(target.surfaceId, target.serial);
	if (armed && (!armed->Wants(ipc::InspectSection::SurfaceComposed) || NeedsTargetStage_(*armed))) {
		armed.reset();
	}
	// Fast path: nothing armed here and nothing in flight, so there is no state to update.
	if (!armed && pending_.load(std::memory_order_acquire) == 0) {
		return;
	}

	std::vector<Outgoing_> out;
	{
		const std::lock_guard lock(mutex_);
		const auto deviceIt = devices_.find(present.Device().device);
		if (deviceIt == devices_.end()) {
			return;
		}
		Device_& device = deviceIt->second;
		if (composedOnly_) {
			// Without the TargetComplete subscription this hook does that hook's bookkeeping.
			CountPresents_(device, present);
		}
		// This present's own composed stage is recorded before anything is settled, so its capture is never settled
		// as abandoned by its own present.
		for (const std::unique_ptr<Capture_>& capture : device.captures) {
			if (!capture->submitted && capture->armed.surface == target.surfaceId &&
				capture->armed.serial == target.serial) {
				RecordComposedStage_(device, *capture, present);
				break;
			}
		}
		if (composedOnly_ && device.dispatch) {
			CollectFinished_(device, out, 0, Settle_{.surface = target.surfaceId, .serial = target.serial});
			DestroyRetiredSemaphores_(device, false);
		}
		if (armed) {
			if (const std::string unavailable = StartCapture_(device, *armed, present); !unavailable.empty()) {
				for (const ipc::InspectSection section : kSurfaceSections_) {
					if (armed->Wants(section)) {
						out.push_back(
							Outgoing_{.armed = *armed, .surface = {.section = section}, .reason = unavailable});
					}
				}
			}
		}
		RefreshPending_();
	}
	Send_(out);
}

void VulkanInspectionAdapter::CountPresents_(Device_& device, vlay::PresentContext& present)
{
	for (uint32_t iSwapchain = 0; iSwapchain < present.SwapchainCount(); ++iSwapchain) {
		++device.presentsBySwapchain[present.SwapchainAt(iSwapchain)];
	}
}

void VulkanInspectionAdapter::RefreshPending_()
{
	std::size_t total = 0;
	for (const auto& entry : devices_) {
		total += entry.second.captures.size() + entry.second.retiredSemaphores.size();
	}
	pending_.store((uint32_t)total, std::memory_order_release);
}

std::string VulkanInspectionAdapter::StartCapture_(Device_& device, const ifr::ArmedInspection& armed,
												   vlay::PresentContext& present)
{
	const auto swapchainIt = swapchains_.find(present.SwapchainAt(0));
	if (swapchainIt == swapchains_.end()) {
		return "swapchain is protected or lacks TRANSFER_SRC usage";
	}
	const vlay::SwapchainContext& swapchain = swapchainIt->second;
	const std::optional<ipc::PixelLayout> layout = LayoutFor_(swapchain.format);
	if (!layout) {
		return std::format("swapchain format {} is not a capturable 32-bit format", (int)swapchain.format);
	}
	if ((present.Queue().familyFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == 0) {
		return "present queue family has no graphics or compute capability";
	}
	if (device.captures.size() >= kMaxCapturesInFlight) {
		return std::format("{} captures already in flight", device.captures.size());
	}
	const uint32_t imageIndex = present.ImageIndexAt(0);
	if (imageIndex >= swapchain.images.size()) {
		return std::format("image index {} out of range", imageIndex);
	}
	auto capture = std::make_unique<Capture_>(Capture_{
		.armed = armed,
		.swapchain = swapchain.swapchain,
		.swapchainImage = swapchain.images[imageIndex],
		.format = swapchain.format,
		.extent = swapchain.extent,
		.layout = *layout,
		.queue = present.Queue().queue,
	});
	const bool targetStage = NeedsTargetStage_(armed);
	try {
		(void)PrepareDevice_(device, present.Queue().familyIndex);
		AllocateCapture_(device, *capture, targetStage);
		if (targetStage) {
			RecordTargetStage_(device, *capture, present);
		} else {
			RecordComposedStage_(device, *capture, present);
		}
	} catch (const std::exception& e) {
		ReleaseCapture_(device, *capture);
		return e.what();
	}
	device.captures.push_back(std::move(capture));
	return {};
}

const DeviceDispatch& VulkanInspectionAdapter::PrepareDevice_(Device_& device, const uint32_t queueFamily)
{
	if (!device.dispatch) {
		DeviceDispatch dispatch = vlay::LoadDeviceDispatch(device.context);
#define PMON_INSP_REQUIRE(name) vlay::RequireDeviceFunction(dispatch.name, #name);
		PMON_INSP_DEVICE_FUNCTIONS(PMON_INSP_REQUIRE)
#undef PMON_INSP_REQUIRE
		device.dispatch = dispatch;
	}
	const DeviceDispatch& d = *device.dispatch;
	if (device.commandPool != VK_NULL_HANDLE && device.poolFamily != queueFamily) {
		throw std::runtime_error(
			std::format("present queue family changed {} -> {} (unsupported)", device.poolFamily, queueFamily));
	}
	if (device.commandPool == VK_NULL_HANDLE) {
		const VkCommandPoolCreateInfo poolInfo{
			.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
			.pNext = nullptr,
			.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
			.queueFamilyIndex = queueFamily,
		};
		CheckVk(d.CreateCommandPool(d.device, &poolInfo, nullptr, &device.commandPool), "vkCreateCommandPool");
		device.poolFamily = queueFamily;
	}
	return d;
}

void VulkanInspectionAdapter::AllocateCapture_(Device_& device, Capture_& capture, const bool targetStage)
{
	const DeviceDispatch& d = *device.dispatch;
	const uint32_t count = targetStage ? 2u : 1u;
	const VkCommandBufferAllocateInfo allocInfo{
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.pNext = nullptr,
		.commandPool = device.commandPool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = count,
	};
	std::array<VkCommandBuffer, 2> commands{};
	CheckVk(d.AllocateCommandBuffers(d.device, &allocInfo, commands.data()), "vkAllocateCommandBuffers(inspection)");
	if (targetStage) {
		capture.targetCommands = commands[0];
		capture.composedCommands = commands[1];
	} else {
		capture.composedCommands = commands[0];
	}
	for (uint32_t i = 0; i < count; ++i) {
		CheckVk(d.setDeviceLoaderData(d.device, commands[i]), "SetDeviceLoaderData(inspection command buffer)");
	}
	const VkFenceCreateInfo fenceInfo{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .pNext = nullptr, .flags = 0};
	CheckVk(d.CreateFence(d.device, &fenceInfo, nullptr, &capture.fence), "vkCreateFence(inspection)");
	if (targetStage) {
		CheckVk(d.CreateFence(d.device, &fenceInfo, nullptr, &capture.targetFence), "vkCreateFence(inspection target)");
	}
}

void VulkanInspectionAdapter::RecordTargetStage_(Device_& device, Capture_& capture, vlay::PresentContext& present)
{
	const DeviceDispatch& d = *device.dispatch;
	const ifr::ArmedInspection& armed = capture.armed;
	const bool wantsSwapchain = armed.Wants(ipc::InspectSection::SurfaceSwapchain);
	const bool wantsOverlay = armed.Wants(ipc::InspectSection::SurfaceOverlay);
	const bool composedStage = wantsOverlay || armed.Wants(ipc::InspectSection::SurfaceComposed);

	const VkCommandBuffer cmd = capture.targetCommands;
	Begin_(d, cmd);
	if (wantsSwapchain) {
		Image_& image = capture.images.emplace_back(Image_{.section = ipc::InspectSection::SurfaceSwapchain});
		TakeStaging_(device, image.staging, ImageBytes_(capture.extent));
		CopyPresentable_(d, cmd, capture.swapchainImage, capture.extent, image.staging);
	}
	if (wantsOverlay) {
		Offscreen_& offscreen = capture.offscreen;
		TakeOffscreen_(device, offscreen, capture.format, capture.extent);
		Transition_(d, cmd, offscreen.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
					VK_ACCESS_TRANSFER_WRITE_BIT);
		const VkClearColorValue transparent{.float32 = {0.0f, 0.0f, 0.0f, 0.0f}};
		d.CmdClearColorImage(cmd, offscreen.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &transparent, 1,
							 &kColorRange_);
		Transition_(d, cmd, offscreen.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
	}
	if (!composedStage) {
		HostReadBarrier_(d, cmd);
	}
	CheckVk(d.EndCommandBuffer(cmd), "vkEndCommandBuffer(inspection)");

	// Only the target copy reads the swapchain image, so only it joins the present's semaphore chain.
	if (wantsSwapchain) {
		capture.targetDone = CreateSemaphore_(d);
	}
	// With a composed stage to follow, this submission is fenced by targetFence; the composed one is the last.
	Submit_(d, capture.queue, cmd, wantsSwapchain ? present.WaitSemaphores() : std::span<const VkSemaphore>{},
			capture.targetDone, composedStage ? capture.targetFence : capture.fence);
	capture.targetSubmitted = true;
	capture.submitted = !composedStage;
	if (wantsSwapchain) {
		const std::array<VkSemaphore, 1> waits{capture.targetDone};
		present.ReplaceWaitSemaphores(waits);
	}
	if (wantsOverlay && !present.RequestAugmentationTarget(vlay::AugmentationTarget{
							.id = ++lastTargetId_,
							.image = capture.offscreen.image,
							.view = capture.offscreen.view,
							.format = capture.format,
							.extent = capture.extent,
						})) {
		capture.failures.emplace_back(ipc::InspectSection::SurfaceOverlay,
									  "another adapter already requested this present's augmentation target");
	}
}

void VulkanInspectionAdapter::RecordComposedStage_(Device_& device, Capture_& capture, vlay::PresentContext& present)
{
	const DeviceDispatch& d = *device.dispatch;
	const bool wantsOverlay = capture.armed.Wants(ipc::InspectSection::SurfaceOverlay) && capture.failures.empty();
	const bool wantsComposed = capture.armed.Wants(ipc::InspectSection::SurfaceComposed);
	const std::size_t imagesBefore = capture.images.size();
	try {
		const VkCommandBuffer cmd = capture.composedCommands;
		Begin_(d, cmd);
		if (wantsOverlay) {
			Image_& image = capture.images.emplace_back(Image_{
				.section = ipc::InspectSection::SurfaceOverlay,
				.augmented = present.AugmentationsRendered() > 0,
			});
			TakeStaging_(device, image.staging, ImageBytes_(capture.extent));
			Transition_(d, cmd, capture.offscreen.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
						VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
						VK_ACCESS_TRANSFER_READ_BIT);
			CopyToStaging_(d, cmd, capture.offscreen.image, capture.extent, image.staging);
		}
		if (wantsComposed) {
			Image_& image = capture.images.emplace_back(Image_{.section = ipc::InspectSection::SurfaceComposed});
			TakeStaging_(device, image.staging, ImageBytes_(capture.extent));
			CopyPresentable_(d, cmd, capture.swapchainImage, capture.extent, image.staging);
			capture.composedDone = CreateSemaphore_(d);
		}
		HostReadBarrier_(d, cmd);
		CheckVk(d.EndCommandBuffer(cmd), "vkEndCommandBuffer(inspection)");
		Submit_(d, capture.queue, cmd, wantsComposed ? present.WaitSemaphores() : std::span<const VkSemaphore>{},
				capture.composedDone, capture.fence);
		capture.submitted = true;
		if (wantsComposed) {
			const std::array<VkSemaphore, 1> waits{capture.composedDone};
			present.ReplaceWaitSemaphores(waits);
		}
	} catch (const std::exception& e) {
		// The target stage is already on the queue; the fence still has to cover it before anything is reused.
		for (std::size_t i = imagesBefore; i < capture.images.size(); ++i) {
			capture.failures.emplace_back(capture.images[i].section, e.what());
			RecycleStaging_(device, capture.images[i].staging);
		}
		capture.images.resize(imagesBefore);
		if (capture.composedDone != VK_NULL_HANDLE) {
			d.DestroySemaphore(d.device, capture.composedDone, nullptr);
			capture.composedDone = VK_NULL_HANDLE;
		}
		capture.submitted = d.QueueSubmit(capture.queue, 0, nullptr, capture.fence) == VK_SUCCESS;
		ifr::Log(log::Level::Warn, "inspection: composed-stage capture of request {} failed: {}",
				 capture.armed.requestId, e.what());
	}
}

void VulkanInspectionAdapter::TakeStaging_(Device_& device, vlay::HostBuffer& staging, const VkDeviceSize bytes)
{
	if (!device.idleStaging.empty()) {
		staging = device.idleStaging.back();
		device.idleStaging.pop_back();
	}
	vlay::EnsureHostBuffer(*device.dispatch, staging, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
						   VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
}

void VulkanInspectionAdapter::RecycleStaging_(Device_& device, vlay::HostBuffer& staging) const
{
	// Composed-only captures hold one image each; the others may hold one per surface section.
	const std::size_t idleLimit =
		composedOnly_ ? kMaxCapturesInFlight : kMaxCapturesInFlight * kSurfaceSections_.size();
	// `size` is set only once the memory is bound.
	if (staging.size > 0 && device.idleStaging.size() < idleLimit) {
		device.idleStaging.push_back(std::exchange(staging, {}));
	} else {
		vlay::DestroyHostBuffer(*device.dispatch, staging);
	}
}

void VulkanInspectionAdapter::TakeOffscreen_(Device_& device, Offscreen_& offscreen, const VkFormat format,
											 const VkExtent2D extent)
{
	const DeviceDispatch& d = *device.dispatch;
	const auto idle = std::ranges::find_if(device.idleOffscreens, [&](const Offscreen_& candidate) {
		return candidate.format == format && candidate.extent.width == extent.width &&
			   candidate.extent.height == extent.height;
	});
	if (idle != device.idleOffscreens.end()) {
		offscreen = *idle;
		device.idleOffscreens.erase(idle);
		return;
	}
	// The swapchain changed format or extent: the idle targets will not match again.
	for (Offscreen_& stale : device.idleOffscreens) {
		DestroyOffscreen_(d, stale);
	}
	device.idleOffscreens.clear();

	offscreen.format = format;
	offscreen.extent = extent;
	const VkImageCreateInfo imageInfo{
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = format,
		.extent = {.width = extent.width, .height = extent.height, .depth = 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage =
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.queueFamilyIndexCount = 0,
		.pQueueFamilyIndices = nullptr,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	CheckVk(d.CreateImage(d.device, &imageInfo, nullptr, &offscreen.image), "vkCreateImage(inspection)");
	VkMemoryRequirements requirements{};
	d.GetImageMemoryRequirements(d.device, offscreen.image, &requirements);
	const VkMemoryAllocateInfo memoryInfo{
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = nullptr,
		.allocationSize = requirements.size,
		.memoryTypeIndex = vlay::FindMemoryType(d, requirements.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
	};
	CheckVk(d.AllocateMemory(d.device, &memoryInfo, nullptr, &offscreen.memory), "vkAllocateMemory(inspection)");
	CheckVk(d.BindImageMemory(d.device, offscreen.image, offscreen.memory, 0), "vkBindImageMemory(inspection)");
	const VkImageViewCreateInfo viewInfo{
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.image = offscreen.image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = format,
		.components = {},
		.subresourceRange = kColorRange_,
	};
	CheckVk(d.CreateImageView(d.device, &viewInfo, nullptr, &offscreen.view), "vkCreateImageView(inspection)");
}

void VulkanInspectionAdapter::DestroyOffscreen_(const DeviceDispatch& d, Offscreen_& offscreen)
{
	if (offscreen.view != VK_NULL_HANDLE) {
		d.DestroyImageView(d.device, offscreen.view, nullptr);
	}
	if (offscreen.image != VK_NULL_HANDLE) {
		d.DestroyImage(d.device, offscreen.image, nullptr);
	}
	if (offscreen.memory != VK_NULL_HANDLE) {
		d.FreeMemory(d.device, offscreen.memory, nullptr);
	}
	offscreen = {};
}

void VulkanInspectionAdapter::CollectFinished_(Device_& device, std::vector<Outgoing_>& out, const uint64_t waitNs,
											   const Settle_& settle)
{
	const DeviceDispatch& d = *device.dispatch;
	for (auto it = device.captures.begin(); it != device.captures.end();) {
		Capture_& capture = **it;
		if (capture.reading) {
			bool done = false;
			{
				const std::lock_guard lock(readbackMutex_);
				done = capture.readDone;
			}
			if (done) {
				ReleaseCapture_(device, capture);
				it = device.captures.erase(it);
			} else {
				++it;
			}
			continue;
		}
		if (settle.swapchain != VK_NULL_HANDLE && capture.swapchain != settle.swapchain) {
			++it;
			continue;
		}
		// The composed stage of an unsubmitted capture runs on its arming present. That present may be running on
		// another thread right now, so it is settled only when no present in scope can still reach it.
		const bool settled = settle.presentsDone || (settle.surface != 0 && capture.armed.surface == settle.surface &&
													 capture.armed.serial < settle.serial);
		if (!capture.submitted) {
			if (!settled) {
				++it;
				continue;
			}
			// The arming present ended without its composed stage; the target stage (if it went out) is still
			// waited on below, and nothing is submitted on its behalf from this thread.
			for (const ipc::InspectSection section :
				 {ipc::InspectSection::SurfaceOverlay, ipc::InspectSection::SurfaceComposed}) {
				if (capture.armed.Wants(section)) {
					capture.failures.emplace_back(section, "the armed present ended before the composed stage");
				}
			}
		}
		// Waits on the composed fence once that stage went out, else on the target fence. With neither in flight
		// there is no GPU work to wait for, so the capture is reported as failed rather than read back.
		const bool inFlight = capture.submitted || capture.targetSubmitted;
		const VkFence fence = capture.submitted ? capture.fence : capture.targetFence;
		const VkResult status = !inFlight	 ? VK_ERROR_UNKNOWN
								: waitNs > 0 ? d.WaitForFences(d.device, 1, &fence, VK_TRUE, waitNs)
											 : d.GetFenceStatus(d.device, fence);
		if (status == VK_NOT_READY || (status == VK_TIMEOUT && waitNs == 0)) {
			++it;
			continue;
		}
		const bool leaked = status == VK_TIMEOUT;
		const std::string reason = leaked				  ? "capture still in flight at teardown"
								   : status != VK_SUCCESS ? std::format("capture fence returned {}", (int)status)
														  : QueueReadback_(d, capture);
		if (reason.empty()) {
			++it;
			continue;
		}
		for (const Image_& image : capture.images) {
			capture.failures.emplace_back(image.section, reason);
		}
		for (const auto& failure : capture.failures) {
			out.push_back(
				Outgoing_{.armed = capture.armed, .surface = {.section = failure.first}, .reason = failure.second});
		}
		if (leaked) {
			// Still executing at teardown: the objects cannot be destroyed safely, so they are leaked.
			ifr::Log(log::Level::Warn, "inspection: capture of request {} still in flight at teardown; leaked",
					 capture.armed.requestId);
			(void)it->release();
		} else {
			ReleaseCapture_(device, capture);
		}
		it = device.captures.erase(it);
	}
}

void VulkanInspectionAdapter::ReleaseCapture_(Device_& device, Capture_& capture)
{
	if (!device.dispatch) {
		return;
	}
	const DeviceDispatch& d = *device.dispatch;
	for (Image_& image : capture.images) {
		RecycleStaging_(device, image.staging);
	}
	if (capture.offscreen.view != VK_NULL_HANDLE && device.idleOffscreens.size() < kMaxCapturesInFlight) {
		device.idleOffscreens.push_back(capture.offscreen);
	} else {
		DestroyOffscreen_(d, capture.offscreen);
	}
	for (const VkCommandBuffer cmd : {capture.targetCommands, capture.composedCommands}) {
		if (cmd != VK_NULL_HANDLE) {
			d.FreeCommandBuffers(d.device, device.commandPool, 1, &cmd);
		}
	}
	for (const VkFence fence : {capture.fence, capture.targetFence}) {
		if (fence != VK_NULL_HANDLE) {
			d.DestroyFence(d.device, fence, nullptr);
		}
	}
	const auto presentsIt = device.presentsBySwapchain.find(capture.swapchain);
	const uint64_t swapchainPresents = presentsIt != device.presentsBySwapchain.end() ? presentsIt->second : 0;
	for (const VkSemaphore semaphore : {capture.targetDone, capture.composedDone}) {
		if (semaphore != VK_NULL_HANDLE) {
			device.retiredSemaphores.push_back(
				RetiredSemaphore_{.semaphore = semaphore,
								  .swapchain = capture.swapchain,
								  .destroyAtPresent = swapchainPresents + kRetirePresents_});
		}
	}
	capture = Capture_{};
}

void VulkanInspectionAdapter::DestroyIdle_(Device_& device)
{
	for (vlay::HostBuffer& staging : device.idleStaging) {
		vlay::DestroyHostBuffer(*device.dispatch, staging);
	}
	device.idleStaging.clear();
	for (Offscreen_& offscreen : device.idleOffscreens) {
		DestroyOffscreen_(*device.dispatch, offscreen);
	}
	device.idleOffscreens.clear();
}

std::string VulkanInspectionAdapter::QueueReadback_(const DeviceDispatch& dispatch, Capture_& capture)
{
	{
		const std::lock_guard lock(readbackMutex_);
		if (!readbackThread_.joinable() || readbackPid_ != getpid()) {
			if (readbackThread_.joinable()) {
				// Forked child: the parent's thread does not exist here.
				readbackThread_.detach();
			}
			sigset_t all{};
			sigfillset(&all);
			sigset_t previous{};
			(void)pthread_sigmask(SIG_SETMASK, &all, &previous);
			try {
				readbackThread_ = std::thread([this] { ReadbackLoop_(); });
			} catch (const std::system_error& e) {
				(void)pthread_sigmask(SIG_SETMASK, &previous, nullptr);
				return std::format("readback thread failed to start: {}", e.what());
			}
			(void)pthread_sigmask(SIG_SETMASK, &previous, nullptr);
			readbackPid_ = getpid();
		}
		readbackJobs_.push_back(ReadbackJob_{.dispatch = dispatch, .capture = &capture});
	}
	capture.reading = true;
	readbackWake_.notify_one();
	return {};
}

bool VulkanInspectionAdapter::WaitForReadbacks_(const Device_& device, const uint64_t waitNs)
{
	std::unique_lock lock(readbackMutex_);
	return readbackIdle_.wait_for(lock, std::chrono::nanoseconds(waitNs), [&] {
		return std::ranges::all_of(device.captures, [](const std::unique_ptr<Capture_>& capture) {
			return !capture->reading || capture->readDone;
		});
	});
}

void VulkanInspectionAdapter::ReadbackLoop_()
{
	for (;;) {
		std::optional<ReadbackJob_> job;
		{
			std::unique_lock lock(readbackMutex_);
			readbackWake_.wait(lock, [&] { return readbackStop_ || !readbackJobs_.empty(); });
			if (readbackJobs_.empty()) {
				return;
			}
			job.emplace(std::move(readbackJobs_.front()));
			readbackJobs_.pop_front();
		}
		ReadBack_(job->dispatch, *job->capture);
		{
			const std::lock_guard lock(readbackMutex_);
			job->capture->readDone = true;
		}
		readbackIdle_.notify_all();
	}
}

void VulkanInspectionAdapter::ReadBack_(const DeviceDispatch& dispatch, const Capture_& capture)
{
	const ipc::InspectSurface header{
		.requestId = capture.armed.requestId,
		.surface = capture.armed.surface,
		.serial = capture.armed.serial,
		.width = capture.extent.width,
		.height = capture.extent.height,
		.rowPitch = capture.extent.width * 4,
		.layout = capture.layout,
		.bytes = ImageBytes_(capture.extent),
	};
	std::vector<Outgoing_> out;
	for (const Image_& image : capture.images) {
		Outgoing_& outgoing = out.emplace_back(Outgoing_{.armed = capture.armed, .surface = header});
		outgoing.surface.section = image.section;
		outgoing.surface.augmented = image.augmented ? 1 : 0;
		try {
			outgoing.fd = ReadbackToMemfd_(dispatch, image.staging, (std::size_t)header.bytes);
		} catch (const std::exception& e) {
			outgoing.reason = e.what();
		}
	}
	for (const auto& failure : capture.failures) {
		out.push_back(
			Outgoing_{.armed = capture.armed, .surface = {.section = failure.first}, .reason = failure.second});
	}
	Send_(out);
}

void VulkanInspectionAdapter::DestroyRetiredSemaphores_(Device_& device, const bool all)
{
	const DeviceDispatch& d = *device.dispatch;
	std::erase_if(device.retiredSemaphores, [&](const RetiredSemaphore_& retired) {
		if (!all) {
			// A swapchain without a counter was destroyed, which required its presents to be complete.
			const auto presentsIt = device.presentsBySwapchain.find(retired.swapchain);
			if (presentsIt != device.presentsBySwapchain.end() && presentsIt->second < retired.destroyAtPresent) {
				return false;
			}
		}
		d.DestroySemaphore(d.device, retired.semaphore, nullptr);
		return true;
	});
}

void VulkanInspectionAdapter::Send_(std::vector<Outgoing_>& out)
{
	for (Outgoing_& outgoing : out) {
		if (!outgoing.fd.Valid()) {
			port_.SendPart(outgoing.armed, outgoing.surface.section, ipc::InspectStatus::Unavailable, 0,
						   std::move(outgoing.reason));
			continue;
		}
		const ipc::EmitResult result = port_.SendSurface(outgoing.surface, outgoing.fd.Get());
		ifr::Log(result == ipc::EmitResult::Sent ? log::Level::Info : log::Level::Warn,
				 "inspection: {} surface of request {} ({}x{}, serial {}) {}",
				 ipc::InspectSectionToken(outgoing.surface.section), outgoing.armed.requestId, outgoing.surface.width,
				 outgoing.surface.height, outgoing.surface.serial, ipc::EmitResultToken(result));
	}
}

namespace {
/// Builds the inspection adapter when the inspection port is active. Otherwise the module is not installed in this
/// process: records a warning (logged, and shown in framework.describe) naming the port's environment and returns null.
/// The adapter captures composed-only when the inspection port says so (the composed-only module without the full one).
std::unique_ptr<vlay::IVulkanAdapter> CreateInspectionAdapter_(vlay::ModuleInstallContext& context, const char* token)
{
	if (!context.runtime.Services().Inspection().Enabled()) {
		std::string warning = std::format("module '{}' requested but inactive: needs {}", token, ipc::kIpcSocketEnv);
		ifr::Log(log::Level::Warn, "{}", warning);
		context.warnings.push_back(std::move(warning));
		return nullptr;
	}
	return std::make_unique<VulkanInspectionAdapter>(context.runtime.Services());
}

/// Full inspection: every surface section and the adapter's target stage.
std::unique_ptr<vlay::IVulkanAdapter> CreateInspection_(vlay::ModuleInstallContext& context)
{
	return CreateInspectionAdapter_(context, ifr::kInspectionModule);
}

/// Composed-only inspection; the full module owns the adapter when both tokens are requested.
std::unique_ptr<vlay::IVulkanAdapter> CreateInspectionComposed_(vlay::ModuleInstallContext& context)
{
	if (context.runtime.Config().Requests(ifr::kInspectionModule)) {
		return nullptr;
	}
	return CreateInspectionAdapter_(context, ifr::kInspectionComposedModule);
}

/// Inspection is in hook order after overlay (300); composed-only (410) follows the full module (400).
const vlay::VulkanModuleRegistrar kInspectionRegistrar{vlay::VulkanModuleInfo{
	.token = ifr::kInspectionModule,
	.order = 400,
	.create = &CreateInspection_,
}};
const vlay::VulkanModuleRegistrar kInspectionComposedRegistrar{vlay::VulkanModuleInfo{
	.token = ifr::kInspectionComposedModule,
	.order = 410,
	.create = &CreateInspectionComposed_,
}};
} // namespace
} // namespace pmon::lin::insp::vk
