// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/EditBuilders.h>
#include <VulkanLayerCore/LayerContexts.h>

#include <limits> // IWYU pragma: keep (vk_small_containers.hpp uses std::numeric_limits without including it)
#include <vulkan/utility/vk_small_containers.hpp>
#include <vulkan/vulkan_core.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace pmon::lin::vlay {
/// Core-assigned identity of one swapchain within a present batch.
struct PresentTarget
{
	/// Identity of the presented swapchain.
	SurfaceId surfaceId = 0;
	/// 1-based present serial of that swapchain (counts present calls, including failed ones).
	uint64_t serial = 0;
};

/// Transparent offscreen image a TargetComplete adapter asks augmenting adapters to draw into (overlay-only
/// capture). Contract: same format and extent as the batch's first swapchain; work already submitted on the present
/// queue cleared it to transparent and left it in COLOR_ATTACHMENT_OPTIMAL; augmenters submit on the present queue,
/// leave it in COLOR_ATTACHMENT_OPTIMAL, and wait on and signal no semaphores (queue submission order plus the
/// requester's ALL_COMMANDS barriers order the work).
struct AugmentationTarget
{
	/// Requester-unique id; changes whenever the image or view changes (augmenters key cached state on it).
	uint64_t id = 0;
	/// Offscreen image to draw into (COLOR_ATTACHMENT_OPTIMAL before and after).
	VkImage image = VK_NULL_HANDLE;
	/// Color view of `image`.
	VkImageView view = VK_NULL_HANDLE;
	/// Format of `image`.
	VkFormat format = VK_FORMAT_UNDEFINED;
	/// Extent of `image`.
	VkExtent2D extent{};
};

/// Per-call state for one intercepted vkQueuePresentKHR, passed through every subscribed adapter.
/// Adapters chain GPU work by consuming the current wait semaphores and replacing them with their own, and may
/// chain extension structures into the downstream present info; the core then presents with the effective
/// state. Not shared across threads. Typical presents (up to 8 waits, 4 swapchains) do not allocate.
class PresentContext
{
public:
	/// Captures the application's present info; the effective wait set starts as the app's semaphores.
	/// `targets` holds one entry per swapchain in `appInfo` order.
	PresentContext(QueueContext queue, std::shared_ptr<const DeviceContext> device, const VkPresentInfoKHR& appInfo,
				   std::span<const PresentTarget> targets);

	/// Queue the application presents on.
	[[nodiscard]] const QueueContext& Queue() const { return queue_; }
	/// Device owning the queue.
	[[nodiscard]] const DeviceContext& Device() const { return *device_; }
	/// Original application present info (unmodified; `pResults` is shared with the downstream copy).
	[[nodiscard]] const VkPresentInfoKHR& AppPresentInfo() const { return appInfo_; }
	/// Number of swapchains in this present batch.
	[[nodiscard]] uint32_t SwapchainCount() const { return appInfo_.swapchainCount; }
	/// Swapchain at `index` (precondition: index < SwapchainCount()).
	[[nodiscard]] VkSwapchainKHR SwapchainAt(uint32_t index) const;
	/// Image index presented for the swapchain at `index` (precondition: index < SwapchainCount()).
	[[nodiscard]] uint32_t ImageIndexAt(uint32_t index) const;
	/// Surface identity and present serial of the swapchain at `index` (zeros when the core had none).
	[[nodiscard]] PresentTarget TargetAt(uint32_t index) const;

	/// Semaphores the downstream present will currently wait on (app set until an adapter replaces it).
	[[nodiscard]] std::span<const VkSemaphore> WaitSemaphores() const;
	/// Replaces the effective wait set; the caller must have made its own GPU work wait on the previous set.
	void ReplaceWaitSemaphores(std::span<const VkSemaphore> semaphores);
	/// True once any adapter replaced the application's wait semaphores.
	[[nodiscard]] bool WaitSemaphoresReplaced() const { return waitSemaphoresReplaced_; }

	/// Asks augmenting adapters to also draw into `target` after MutatePresentAugment (TargetComplete only); false when
	/// a target is already requested for this present.
	bool RequestAugmentationTarget(const AugmentationTarget& target);
	/// The requested augmentation target, if any.
	[[nodiscard]] const std::optional<AugmentationTarget>& RequestedAugmentationTarget() const
	{
		return augmentationTarget_;
	}
	/// Augmenting adapters that rendered into the requested target (set by the core before MutatePresentComposed).
	[[nodiscard]] uint32_t AugmentationsRendered() const { return augmentationsRendered_; }
	/// Records how many augmenting adapters rendered into the target. Core use only.
	void SetAugmentationsRendered(const uint32_t count) { augmentationsRendered_ = count; }

	/// Zero-initialized array of `count` values owned by this context until the downstream present returns. Arrays
	/// a chained structure points to (e.g. `VkPresentIdKHR::pPresentIds`) must live here or in storage that
	/// outlives the present: the driver reads them after MutatePresentAugment returned. Empty when the per-present
	/// chain storage is full (recorded as a conflict).
	template <typename T>
	[[nodiscard]] std::span<T> AllocateChainArray(const std::size_t count)
	{
		static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>,
					  "chain arrays are never destroyed");
		static_assert(alignof(T) <= alignof(std::max_align_t), "chain storage is max_align_t aligned");
		if (count == 0) {
			return {};
		}
		void* const pBytes =
			count <= kChainStorageBytes / sizeof(T) ? AllocateChainBytes_(count * sizeof(T), alignof(T)) : nullptr;
		if (pBytes == nullptr) {
			RecordChainRequest_(kChainStorageKind_, count * sizeof(T), EditStatus::Conflict, kChainStorageFull_);
			return {};
		}
		T* const pItems = static_cast<T*>(pBytes);
		for (std::size_t i = 0; i < count; ++i) {
			std::construct_at(pItems + i);
		}
		return std::span<T>(pItems, count);
	}
	/// Links a copy of `info` (a Vulkan structure with `sType`/`pNext`) into the downstream present info chain.
	/// Only the structure itself is copied: any array it points to must come from AllocateChainArray (or outlive
	/// the present). Refused (false) when the application or another adapter already chained the same `sType`, or
	/// when the per-present chain storage is full. Every request is recorded (ChainRecords).
	template <typename T>
	bool ChainPresentInfo(const T& info)
	{
		static_assert(std::is_trivially_copyable_v<T>, "present chain entries are copied bytewise");
		static_assert(
			requires {
				info.sType;
				info.pNext;
			}, "present chain entries need sType and pNext");
		return ChainPresentInfo_(&info, sizeof(T), alignof(T), info.sType);
	}
	/// True when any adapter asked to chain a structure or allocate chain storage during this present.
	[[nodiscard]] bool HasChainRequests() const { return !chainRequests_.empty(); }
	/// Every chain request so far, in arrival order (`requester`; `kind` "present_chain" with `value` = sType, or
	/// "present_chain_storage" with `value` = bytes; `status`; `reason` for conflicts). Allocates; for logging.
	[[nodiscard]] std::vector<EditRecord> ChainRecords() const;
	/// Hash of the chain requests (requester, kind, value, status) so the core can log only when the pattern
	/// changes instead of on every present. 0 when there were none.
	[[nodiscard]] uint64_t ChainSignature() const;
	/// Names the adapter whose present-stage hook runs next, for conflict attribution. Core use only.
	void SetRequester(const std::string* requester) { requester_ = requester; }

	/// Present info to hand downstream: the app info with the effective wait set and chained structures. The
	/// result borrows this context's storage and must not outlive it.
	[[nodiscard]] VkPresentInfoKHR BuildDownstreamPresentInfo();

	/// Records CLOCK_MONOTONIC timestamps bracketing the downstream vkQueuePresentKHR call.
	void RecordDownstreamTiming(int64_t startNs, int64_t endNs);
	/// Monotonic ns immediately before the downstream present call (0 before it ran).
	[[nodiscard]] int64_t DownstreamStartNs() const { return downstreamStartNs_; }
	/// Monotonic ns immediately after the downstream present returned (0 before it ran).
	[[nodiscard]] int64_t DownstreamEndNs() const { return downstreamEndNs_; }
private:
	/// One chain request, kept allocation-free until ChainRecords formats it.
	struct ChainRequest_
	{
		/// Requesting adapter's name (registry-owned); null outside the core's fan-out.
		const std::string* requester = nullptr;
		/// Edit kind token (static string).
		const char* kind = nullptr;
		/// sType for chained structures, byte count for storage requests.
		uint64_t value = 0;
		/// Outcome.
		EditStatus status = EditStatus::Applied;
		/// Why a request conflicted (static string; empty otherwise).
		const char* reason = "";
	};

	/// Bytes of per-present storage for chained structures and their arrays (several small timing/id structs fit).
	static constexpr std::size_t kChainStorageBytes = 256;
	/// Edit kind of AllocateChainArray requests.
	static constexpr const char* kChainStorageKind_ = "present_chain_storage";
	/// Conflict reason when chain storage is exhausted.
	static constexpr const char* kChainStorageFull_ = "per-present chain storage is full";

	/// Bump-allocates `size` bytes aligned to `align` from `chainStorage_`; null when it does not fit.
	[[nodiscard]] void* AllocateChainBytes_(std::size_t size, std::size_t align);
	/// Type-erased ChainPresentInfo: copies `size` bytes aligned to `align` and remembers the entry.
	bool ChainPresentInfo_(const void* info, std::size_t size, std::size_t align, VkStructureType sType);
	/// Records one chain request attributed to the running adapter.
	void RecordChainRequest_(const char* kind, uint64_t value, EditStatus status, const char* reason);

	/// Queue snapshot from the core queue map.
	QueueContext queue_;
	/// Device snapshot (shared with the core; kept alive for the duration of the call).
	std::shared_ptr<const DeviceContext> device_;
	/// Application present info as passed to the layer.
	VkPresentInfoKHR appInfo_;
	/// Surface identity and serial per swapchain, in `appInfo_` order.
	vku::small::vector<PresentTarget, 4> targets_;
	/// Effective wait semaphores for the downstream present.
	vku::small::vector<VkSemaphore, 8> waitSemaphores_;
	/// Set when an adapter called ReplaceWaitSemaphores.
	bool waitSemaphoresReplaced_ = false;
	/// See RequestedAugmentationTarget.
	std::optional<AugmentationTarget> augmentationTarget_;
	/// See AugmentationsRendered.
	uint32_t augmentationsRendered_ = 0;
	/// Backing bytes for chained structures and chain arrays (alive until the context is destroyed, which is
	/// after the downstream present returned).
	alignas(std::max_align_t) std::array<std::byte, kChainStorageBytes> chainStorage_{};
	/// Bytes of `chainStorage_` in use.
	std::size_t chainStorageUsed_ = 0;
	/// Byte offsets of chained structures in `chainStorage_`, in request order.
	vku::small::vector<uint16_t, 4> chainOffsets_;
	/// Every chain request, applied and refused, in arrival order.
	vku::small::vector<ChainRequest_, 4> chainRequests_;
	/// Adapter whose present-stage hook is running (null outside the core's fan-out).
	const std::string* requester_ = nullptr;
	/// See DownstreamStartNs.
	int64_t downstreamStartNs_ = 0;
	/// See DownstreamEndNs.
	int64_t downstreamEndNs_ = 0;
};
} // namespace pmon::lin::vlay
