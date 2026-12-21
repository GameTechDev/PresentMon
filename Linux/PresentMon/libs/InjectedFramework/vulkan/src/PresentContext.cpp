// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/PresentContext.h>

#include <cstdint>
#include <cstring>
#include <format>
#include <utility>

namespace pmon::lin::vlay {
namespace {
constexpr const char* kKindPresentChain = "present_chain";
} // namespace

PresentContext::PresentContext(QueueContext queue, std::shared_ptr<const DeviceContext> device,
							   const VkPresentInfoKHR& appInfo, const std::span<const PresentTarget> targets)
	: queue_(std::move(queue))
	, device_(std::move(device))
	, appInfo_(appInfo)
{
	targets_.PushBackFrom(targets);
	if (appInfo_.pWaitSemaphores != nullptr) {
		waitSemaphores_.PushBackFrom(std::span(appInfo_.pWaitSemaphores, appInfo_.waitSemaphoreCount));
	}
}

VkSwapchainKHR PresentContext::SwapchainAt(const uint32_t index) const
{
	return appInfo_.pSwapchains != nullptr ? appInfo_.pSwapchains[index] : VK_NULL_HANDLE;
}

uint32_t PresentContext::ImageIndexAt(const uint32_t index) const
{
	return appInfo_.pImageIndices != nullptr ? appInfo_.pImageIndices[index] : 0;
}

PresentTarget PresentContext::TargetAt(const uint32_t index) const
{
	return index < targets_.size() ? targets_[index] : PresentTarget{};
}

std::span<const VkSemaphore> PresentContext::WaitSemaphores() const
{
	return std::span(waitSemaphores_.data(), waitSemaphores_.size());
}

void PresentContext::ReplaceWaitSemaphores(const std::span<const VkSemaphore> semaphores)
{
	waitSemaphores_.clear();
	waitSemaphores_.PushBackFrom(semaphores);
	waitSemaphoresReplaced_ = true;
}

bool PresentContext::RequestAugmentationTarget(const AugmentationTarget& target)
{
	if (augmentationTarget_) {
		return false;
	}
	augmentationTarget_ = target;
	return true;
}

void PresentContext::RecordChainRequest_(const char* kind, const uint64_t value, const EditStatus status,
										 const char* reason)
{
	chainRequests_.emplace_back(ChainRequest_{
		.requester = requester_,
		.kind = kind,
		.value = value,
		.status = status,
		.reason = reason,
	});
}

void* PresentContext::AllocateChainBytes_(const std::size_t size, const std::size_t align)
{
	const std::size_t offset = (chainStorageUsed_ + align - 1) / align * align;
	if (offset + size > chainStorage_.size()) {
		return nullptr;
	}
	chainStorageUsed_ = offset + size;
	return chainStorage_.data() + offset;
}

bool PresentContext::ChainPresentInfo_(const void* info, const std::size_t size, const std::size_t align,
									   const VkStructureType sType)
{
	// One structure per sType in the whole chain: a second copy would be ambiguous to the driver.
	for (const auto* pEntry = static_cast<const VkBaseInStructure*>(appInfo_.pNext); pEntry != nullptr;
		 pEntry = pEntry->pNext) {
		if (pEntry->sType == sType) {
			RecordChainRequest_(kKindPresentChain, (uint64_t)sType, EditStatus::Conflict,
								"the application already chains this structure");
			return false;
		}
	}
	for (const uint16_t offset : chainOffsets_) {
		if (reinterpret_cast<const VkBaseInStructure*>(chainStorage_.data() + offset)->sType == sType) {
			RecordChainRequest_(kKindPresentChain, (uint64_t)sType, EditStatus::Conflict,
								"another adapter already chained this structure");
			return false;
		}
	}

	auto* const pEntry = static_cast<std::byte*>(AllocateChainBytes_(size, align));
	if (pEntry == nullptr) {
		RecordChainRequest_(kKindPresentChain, (uint64_t)sType, EditStatus::Conflict, kChainStorageFull_);
		return false;
	}
	std::memcpy(pEntry, info, size);
	chainOffsets_.emplace_back((uint16_t)(pEntry - chainStorage_.data()));
	RecordChainRequest_(kKindPresentChain, (uint64_t)sType, EditStatus::Applied, "");
	return true;
}

std::vector<EditRecord> PresentContext::ChainRecords() const
{
	std::vector<EditRecord> records;
	records.reserve(chainRequests_.size());
	for (const ChainRequest_& request : chainRequests_) {
		records.push_back(EditRecord{
			.requester = request.requester != nullptr ? *request.requester : std::string("unknown"),
			.kind = request.kind,
			.value = std::format("{}", request.value),
			.status = request.status,
			.reason = request.reason,
		});
	}
	return records;
}

uint64_t PresentContext::ChainSignature() const
{
	if (chainRequests_.empty()) {
		return 0;
	}
	// FNV-1a over the identifying fields; requester and kind are stable pointers for the registry's lifetime.
	constexpr uint64_t kFnvOffset = 14695981039346656037ull;
	constexpr uint64_t kFnvPrime = 1099511628211ull;
	uint64_t hash = kFnvOffset;
	const auto mix = [&](const uint64_t word) {
		hash ^= word;
		hash *= kFnvPrime;
	};
	for (const ChainRequest_& request : chainRequests_) {
		mix(reinterpret_cast<uintptr_t>(request.requester));
		mix(reinterpret_cast<uintptr_t>(request.kind));
		mix(request.value);
		mix((uint64_t)request.status);
	}
	return hash != 0 ? hash : 1;
}

VkPresentInfoKHR PresentContext::BuildDownstreamPresentInfo()
{
	VkPresentInfoKHR info = appInfo_;
	info.waitSemaphoreCount = (uint32_t)waitSemaphores_.size();
	info.pWaitSemaphores = waitSemaphores_.empty() ? nullptr : waitSemaphores_.data();

	// Chained structures go in front of the application's chain, in request order; the application's own
	// structures are never rewritten.
	const void* next = appInfo_.pNext;
	for (std::size_t i = chainOffsets_.size(); i-- > 0;) {
		auto* pEntry = reinterpret_cast<VkBaseOutStructure*>(chainStorage_.data() + chainOffsets_[i]);
		pEntry->pNext = static_cast<VkBaseOutStructure*>(const_cast<void*>(next));
		next = pEntry;
	}
	info.pNext = next;
	return info;
}

void PresentContext::RecordDownstreamTiming(const int64_t startNs, const int64_t endNs)
{
	downstreamStartNs_ = startNs;
	downstreamEndNs_ = endNs;
}
} // namespace pmon::lin::vlay
