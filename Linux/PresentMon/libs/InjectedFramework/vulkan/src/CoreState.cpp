// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CoreState.h"

#include <InjectedFramework/Log.h>

#include <CommonUtilities/log/LogLevel.h>

#include <utility>

namespace pmon::lin::vlay {
using namespace util;

CoreState& CoreState::Get()
{
	// Leaked on purpose: detours can still run from other threads during static destruction at exit.
	static CoreState* const pState = new CoreState();
	return *pState;
}

std::shared_ptr<const AdapterRegistry> CoreState::Registry() const
{
	const std::lock_guard lock(registryMutex_);
	return registry_;
}

void CoreState::InstallRegistry(std::shared_ptr<const AdapterRegistry> registry)
{
	const std::lock_guard lock(registryMutex_);
	registry_ = std::move(registry);
}

void CoreState::AddInstance(std::shared_ptr<const InstanceContext> instance)
{
	const std::lock_guard lock(mutex_);
	void* const key = DispatchKey(instance->instance);
	instances_[key] = std::move(instance);
}

std::shared_ptr<const InstanceContext> CoreState::FindInstance(const VkInstance instance) const
{
	const std::lock_guard lock(mutex_);
	const auto it = instances_.find(DispatchKey(instance));
	return it != instances_.end() ? it->second : nullptr;
}

void CoreState::RemoveInstance(const VkInstance instance, void* const dispatchKey)
{
	const std::lock_guard lock(mutex_);
	instances_.erase(dispatchKey);
	std::erase_if(physicalDevices_, [&](const auto& entry) { return entry.second == instance; });
}

void CoreState::RoutePhysicalDevices(const VkInstance instance, const std::span<const VkPhysicalDevice> physicalDevices)
{
	const std::lock_guard lock(mutex_);
	for (const VkPhysicalDevice physicalDevice : physicalDevices) {
		physicalDevices_[DispatchKey(physicalDevice)] = instance;
	}
}

std::shared_ptr<const InstanceContext> CoreState::FindInstanceForPhysicalDevice(
	const VkPhysicalDevice physicalDevice) const
{
	const std::lock_guard lock(mutex_);
	const auto physicalIt = physicalDevices_.find(DispatchKey(physicalDevice));
	if (physicalIt == physicalDevices_.end()) {
		return nullptr;
	}
	const auto instanceIt = instances_.find(DispatchKey(physicalIt->second));
	return instanceIt != instances_.end() ? instanceIt->second : nullptr;
}

void CoreState::AddDevice(std::shared_ptr<const DeviceContext> device)
{
	const std::lock_guard lock(mutex_);
	void* const key = DispatchKey(device->device);
	const DeviceContext* const routed = device.get();
	devices_[key] = std::move(device);
	if (!routes_.Insert(key, routed) && !routeOverflowLogged_) {
		routeOverflowLogged_ = true;
		ifr::Log(log::Level::Warn,
				 "more than {} live devices: devices beyond the route table take the locked lookup path",
				 DeviceRouteTable::kCapacity);
	}
}

std::shared_ptr<const DeviceContext> CoreState::FindDevice(const VkDevice device) const
{
	const std::lock_guard lock(mutex_);
	const auto it = devices_.find(DispatchKey(device));
	return it != devices_.end() ? it->second : nullptr;
}

const DeviceContext* CoreState::FindDeviceByKey(void* const dispatchKey,
												std::shared_ptr<const DeviceContext>& keepAlive) const noexcept
{
	if (const DeviceContext* routed = routes_.Find(dispatchKey); routed != nullptr) {
		return routed;
	}
	const std::lock_guard lock(mutex_);
	const auto it = devices_.find(dispatchKey);
	if (it != devices_.end()) {
		keepAlive = it->second;
	} else {
		keepAlive.reset();
	}
	return keepAlive.get();
}

std::size_t CoreState::RemoveDevice(const VkDevice device, void* const dispatchKey)
{
	const std::lock_guard lock(mutex_);
	// The route goes first, so a lock-free reader can no longer reach the device once its map entry is released.
	// The key was taken before the downstream destroy; the handle itself must not be dereferenced here.
	routes_.Remove(dispatchKey);
	devices_.erase(dispatchKey);
	return std::erase_if(queues_, [&](const auto& entry) { return entry.second.device == device; });
}

std::vector<RetiredSwapchain> CoreState::RemoveDeviceSwapchains(const VkDevice device)
{
	std::vector<RetiredSwapchain> retired;
	const std::lock_guard lock(mutex_);
	for (auto it = swapchains_.begin(); it != swapchains_.end();) {
		if (it->second.device != device) {
			++it;
			continue;
		}
		retired.push_back(RetiredSwapchain{
			.swapchain = it->first,
			.context = std::move(it->second.context),
			.surfaceId = it->second.surfaceId,
			.presents = it->second.presents,
		});
		it = swapchains_.erase(it);
	}
	return retired;
}

void CoreState::AddQueue(const QueueContext& queue)
{
	const std::lock_guard lock(mutex_);
	queues_[queue.queue] = queue;
}

std::optional<QueueContext> CoreState::FindQueue(const VkQueue queue) const
{
	const std::lock_guard lock(mutex_);
	const auto it = queues_.find(queue);
	return it != queues_.end() ? std::optional<QueueContext>(it->second) : std::nullopt;
}

void CoreState::AddSwapchain(std::shared_ptr<const SwapchainContext> swapchain)
{
	const std::lock_guard lock(mutex_);
	const VkSwapchainKHR handle = swapchain->swapchain;
	const SurfaceId surfaceId = swapchain->surfaceId;
	const VkDevice device = swapchain->device;
	swapchains_.insert_or_assign(handle, SwapchainRecord_{
											 .context = std::move(swapchain),
											 .surfaceId = surfaceId,
											 .device = device,
											 .presents = 0,
										 });
}

std::optional<SurfaceId> CoreState::FindSurfaceId(const VkSwapchainKHR swapchain) const
{
	const std::lock_guard lock(mutex_);
	const auto it = swapchains_.find(swapchain);
	return it != swapchains_.end() ? std::optional<SurfaceId>(it->second.surfaceId) : std::nullopt;
}

std::optional<RetiredSwapchain> CoreState::RemoveSwapchain(const VkSwapchainKHR swapchain)
{
	const std::lock_guard lock(mutex_);
	const auto it = swapchains_.find(swapchain);
	if (it == swapchains_.end()) {
		return std::nullopt;
	}
	RetiredSwapchain retired{
		.swapchain = swapchain,
		.context = std::move(it->second.context),
		.surfaceId = it->second.surfaceId,
		.presents = it->second.presents,
	};
	swapchains_.erase(it);
	return retired;
}

std::optional<PresentRoute> CoreState::RoutePresent(const VkQueue queue, const VkPresentInfoKHR& presentInfo,
													PresentTargets& targets)
{
	const std::lock_guard lock(mutex_);
	const auto queueIt = queues_.find(queue);
	if (queueIt == queues_.end()) {
		return std::nullopt;
	}
	const auto deviceIt = devices_.find(DispatchKey(queueIt->second.device));
	// No downstream present means the call fails; checked before any identity or serial is assigned.
	if (deviceIt == devices_.end() || deviceIt->second->dispatch.QueuePresentKHR == nullptr) {
		return std::nullopt;
	}

	PresentRoute route{.queue = queueIt->second, .device = deviceIt->second, .untrackedIndices = {}};
	for (uint32_t i = 0; i < presentInfo.swapchainCount && presentInfo.pSwapchains != nullptr; ++i) {
		auto [it, inserted] = swapchains_.try_emplace(presentInfo.pSwapchains[i]);
		if (inserted) {
			// Created through a path the core does not intercept (e.g. shared swapchains): identify it now.
			it->second.surfaceId = identities_.NextSurface();
			it->second.device = queueIt->second.device;
			route.untrackedIndices.emplace_back(i);
		}
		targets.emplace_back(PresentTarget{.surfaceId = it->second.surfaceId, .serial = ++it->second.presents});
	}
	return route;
}
} // namespace pmon::lin::vlay
