// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CommonUtilities/log/LogLevel.h"
#include <bits/basic_string.h>
#include <bits/time.h>
#include <cstdint>
#include <ctime>
#include <time.h>
#include <sys/types.h>
#include <vulkan/vk_platform.h>
#include <vulkan/vulkan_core.h>
#if defined(_WIN32)
#define PMON_VK_LAYER_EXPORT __declspec(dllexport)
#else
#define PMON_VK_LAYER_EXPORT __attribute__((visibility("default")))
#endif

#include "LayerLog.h"
#include <VulkanLayerHost/VulkanCaptureIpc.h>
#include <VulkanLayerHost/VulkanEventTransport.h>

#include <vulkan/vk_layer.h>

#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace vkp = pmon::lin::vkp;
namespace util = pmon::lin::util;

using pmon::lin::vlay::Log;

namespace {
/// Returns a stable dispatch-table key from a Vulkan handle (first pointer word).
template <typename T>
void* DispatchKey_(T handle)
{
	return *reinterpret_cast<void**>(handle);
}

/// Downstream instance dispatch table stored per VkInstance.
struct InstanceDispatch
{
	/// Next layer/instance GetInstanceProcAddr from the loader chain.
	PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
	PFN_vkDestroyInstance destroyInstance = nullptr;
	PFN_vkEnumeratePhysicalDevices enumeratePhysicalDevices = nullptr;
	/// Resolved from downstream GIPA for vkCreateDevice when the global export is unavailable.
	PFN_vkCreateDevice createDevice = nullptr;
};

/// Downstream device dispatch table stored per VkDevice.
struct DeviceDispatch
{
	/// Next layer GetDeviceProcAddr from the loader chain.
	PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
	PFN_vkDestroyDevice destroyDevice = nullptr;
	PFN_vkGetDeviceQueue getDeviceQueue = nullptr;
	PFN_vkGetDeviceQueue2 getDeviceQueue2 = nullptr;
	/// Downstream present entry point (timed before/after in LayerQueuePresentKHR_).
	PFN_vkQueuePresentKHR queuePresentKhr = nullptr;
};

/// Serializes access to the layer's handle → dispatch maps and related loader state.
std::mutex gMutex_;
/// Downstream instance dispatch keyed by loader dispatch slot (`DispatchKey_(instance)`).
std::unordered_map<void*, InstanceDispatch> gInstances_;
/// Parent `VkInstance` for each enumerated physical device (for `vkCreateDevice` routing).
std::unordered_map<void*, VkInstance> gPhysicalDevices_;
/// Downstream device dispatch keyed by loader dispatch slot (`DispatchKey_(device)`).
std::unordered_map<void*, DeviceDispatch> gDevices_;
/// Owning `VkDevice` for each queue handle intercepted on `vkGetDeviceQueue` / present.
std::unordered_map<void*, VkDevice> gQueues_;
/// Loader callback to that enables the layer detour for objects such as queues and command buffers.
PFN_vkSetDeviceLoaderData gSetDeviceLoaderData_ = nullptr;

/// Connected client fd for streaming present events (abstract socket from `PMON_EVENT_SOCKET`).
int gEventFd_ = -1;
/// Ensures `gEventFd_` is connected from the environment at most once per process.
std::once_flag gEventFdOnce_;

/// Lazily connects gEventFd_ from PMON_EVENT_SOCKET for streaming present events.
[[nodiscard]] int VulkanEventSocketFd()
{
	std::call_once(gEventFdOnce_, [] {
		const char* spec = std::getenv(vkp::kPmonEventSocketEnv);
		if (spec == nullptr || spec[0] == '\0') {
			return;
		}
		const auto fd = vkp::ConnectAbstractVulkanEventSocket(spec);
		if (!fd) {
			Log(util::log::Level::Warn, "failed to connect Vulkan capture event socket spec='{}'", spec);
			return;
		}
		gEventFd_ = *fd;
		Log(util::log::Level::Debug, "Vulkan capture events will stream to parent ({}='{}', fd={})",
			vkp::kPmonEventSocketEnv, spec, gEventFd_);
	});
	return gEventFd_;
}

[[nodiscard]] bool SendVulkanCaptureIpcMessage_(const vkp::VulkanCaptureIpcMessage& ipc)
{
	const int eventFd = VulkanEventSocketFd();
	if (eventFd < 0) {
		return false;
	}
	const ssize_t sent = send(eventFd, &ipc, sizeof(ipc), MSG_NOSIGNAL);
	if (sent < 0) {
		Log(util::log::Level::Warn, "Vulkan capture IPC send to {} failed: {}", vkp::kPmonEventSocketEnv,
			std::strerror(errno));
		return false;
	}
	if (static_cast<std::size_t>(sent) != sizeof(ipc)) {
		Log(util::log::Level::Warn, "Vulkan capture IPC short send on {} ({} bytes)", vkp::kPmonEventSocketEnv, sent);
		return false;
	}
	return true;
}
/// Logs once when the first `vkQueuePresentKHR` is intercepted (startup sanity check).
std::atomic<bool> gLoggedFirstPresent_{false};

/// Returns the saved downstream dispatch table for an instance, or empty if unknown.
InstanceDispatch GetInstanceDispatchTable_(VkInstance instance)
{
	const std::lock_guard lock(gMutex_);
	if (auto it = gInstances_.find(DispatchKey_(instance)); it != gInstances_.end()) {
		return it->second;
	}
	return {};
}

/// Returns the saved downstream dispatch table for a device, or empty if unknown.
DeviceDispatch GetDeviceDispatchTable_(VkDevice device)
{
	const std::lock_guard lock(gMutex_);
	if (auto it = gDevices_.find(DispatchKey_(device)); it != gDevices_.end()) {
		return it->second;
	}
	return {};
}

/// Registers a device child handle with the loader so layered dispatch applies to it.
void RegisterDeviceLoaderData_(VkDevice device, void* object, const char* caller)
{
	if (gSetDeviceLoaderData_ != nullptr) {
		gSetDeviceLoaderData_(device, object);
	} else {
		Log(util::log::Level::Warn, "{}: SetDeviceLoaderData is missing", caller);
	}
}

/// Walks a Vulkan `pNext` chain for the first link of type `ChainLink` matching `sType` and `function`.
template <typename ChainLink>
ChainLink* FindInChain_(const void* pNext, VkStructureType sType, VkLayerFunction function)
{
	for (const auto* pChain = reinterpret_cast<const ChainLink*>(pNext); pChain != nullptr;
		 pChain = reinterpret_cast<const ChainLink*>(pChain->pNext)) {
		if (pChain->sType == sType && pChain->function == function) {
			return const_cast<ChainLink*>(pChain);
		}
	}
	return nullptr;
}

/// Returns a short label for VkPhysicalDeviceType in enumeration logs.
const char* PhysicalDeviceTypeName_(VkPhysicalDeviceType type)
{
	switch (type) {
	case VK_PHYSICAL_DEVICE_TYPE_OTHER:
		return "other";
	case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
		return "integrated_gpu";
	case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
		return "discrete_gpu";
	case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
		return "virtual_gpu";
	case VK_PHYSICAL_DEVICE_TYPE_CPU:
		return "cpu";
	default:
		return "unknown";
	}
}

/// Human-readable GPU/device name for logs (empty when properties cannot be queried).
[[nodiscard]] std::string PhysicalDeviceDisplayName_(VkPhysicalDevice physicalDevice)
{
	VkInstance instance = VK_NULL_HANDLE;
	InstanceDispatch dispatch{};
	{
		const std::lock_guard lock(gMutex_);
		if (const auto physicalIt = gPhysicalDevices_.find(DispatchKey_(physicalDevice));
			physicalIt != gPhysicalDevices_.end()) {
			instance = physicalIt->second;
			if (const auto instanceIt = gInstances_.find(DispatchKey_(instance)); instanceIt != gInstances_.end()) {
				dispatch = instanceIt->second;
			}
		}
	}
	if (instance == VK_NULL_HANDLE || dispatch.getInstanceProcAddr == nullptr) {
		return {};
	}
	const auto pfnGetPhysicalDeviceProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
		dispatch.getInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"));
	if (pfnGetPhysicalDeviceProperties == nullptr) {
		return {};
	}
	VkPhysicalDeviceProperties properties{};
	pfnGetPhysicalDeviceProperties(physicalDevice, &properties);
	return properties.deviceName;
}

/// Intercepts vkCreateInstance: advances loader chain, calls downstream, caches dispatch table (via GIPA). [dispatch]
VKAPI_ATTR VkResult VKAPI_CALL LayerCreateInstance_(const VkInstanceCreateInfo* pCreateInfo,
													const VkAllocationCallbacks* pAllocator, VkInstance* pInstance)
{
	if (pCreateInfo == nullptr || pInstance == nullptr) {
		Log(util::log::Level::Error, "LayerCreateInstance_: pCreateInfo or pInstance is null");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	VkLayerInstanceCreateInfo* pLinkInfo = FindInChain_<VkLayerInstanceCreateInfo>(
		pCreateInfo->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, VK_LAYER_LINK_INFO);
	if (pLinkInfo == nullptr || pLinkInfo->u.pLayerInfo == nullptr) {
		Log(util::log::Level::Error, "LayerCreateInstance_: missing VK_LAYER_LINK_INFO in pNext chain");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	const auto nextGipa = pLinkInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	// Move to the next layer in the stack before calling downstream create.
	pLinkInfo->u.pLayerInfo = pLinkInfo->u.pLayerInfo->pNext;

	auto pfnCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(nextGipa(nullptr, "vkCreateInstance"));
	const VkResult result = pfnCreateInstance(pCreateInfo, pAllocator, pInstance);
	if (result != VK_SUCCESS) {
		Log(util::log::Level::Debug, "LayerCreateInstance_: downstream vkCreateInstance returned {}",
			static_cast<int>(result));
		return result;
	}

	InstanceDispatch dispatch;
	dispatch.getInstanceProcAddr = nextGipa;
	dispatch.destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(nextGipa(*pInstance, "vkDestroyInstance"));
	dispatch.enumeratePhysicalDevices =
		reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(nextGipa(*pInstance, "vkEnumeratePhysicalDevices"));
	dispatch.createDevice = reinterpret_cast<PFN_vkCreateDevice>(nextGipa(*pInstance, "vkCreateDevice"));

	const std::lock_guard lock(gMutex_);
	gInstances_[DispatchKey_(*pInstance)] = dispatch;
	Log(util::log::Level::Debug, "VkInstance {} created; layer dispatch installed", static_cast<void*>(*pInstance));
	return result;
}

/// Forwards destroy to downstream and drops cached instance dispatch. [dispatch]
VKAPI_ATTR void VKAPI_CALL LayerDestroyInstance_(VkInstance instance, const VkAllocationCallbacks* pAllocator)
{
	const auto dispatch = GetInstanceDispatchTable_(instance);
	if (dispatch.destroyInstance != nullptr) {
		dispatch.destroyInstance(instance, pAllocator);
	} else {
		Log(util::log::Level::Warn, "LayerDestroyInstance_: no downstream dispatch for instance {}",
			static_cast<void*>(instance));
	}
	const std::lock_guard lock(gMutex_);
	gInstances_.erase(DispatchKey_(instance));
	Log(util::log::Level::Debug, "VkInstance {} destroyed", static_cast<void*>(instance));
}

/// Forwards enumeration and records physical-device → instance for later vkCreateDevice routing. [dispatch]
VKAPI_ATTR VkResult VKAPI_CALL LayerEnumeratePhysicalDevices_(VkInstance instance, uint32_t* pPhysicalDeviceCount,
															  VkPhysicalDevice* pPhysicalDevices)
{
	const auto dispatch = GetInstanceDispatchTable_(instance);
	if (dispatch.enumeratePhysicalDevices == nullptr) {
		Log(util::log::Level::Error, "LayerEnumeratePhysicalDevices_: missing downstream dispatch");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	const VkResult result = dispatch.enumeratePhysicalDevices(instance, pPhysicalDeviceCount, pPhysicalDevices);
	if ((result == VK_SUCCESS || result == VK_INCOMPLETE) && pPhysicalDeviceCount != nullptr) {
		if (pPhysicalDevices == nullptr) {
			Log(util::log::Level::Debug, "vkEnumeratePhysicalDevices on instance {}: count={}",
				static_cast<void*>(instance), *pPhysicalDeviceCount);
		} else {
			const auto pfnGetPhysicalDeviceProperties =
				dispatch.getInstanceProcAddr != nullptr
					? reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
						  dispatch.getInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"))
					: nullptr;
			for (uint32_t i = 0; i < *pPhysicalDeviceCount; ++i) {
				const VkPhysicalDevice physicalDevice = pPhysicalDevices[i];
				if (pfnGetPhysicalDeviceProperties != nullptr) {
					VkPhysicalDeviceProperties properties{};
					pfnGetPhysicalDeviceProperties(physicalDevice, &properties);
					Log(util::log::Level::Debug,
						"physical device [{}] \"{}\" type={} vendorId=0x{:04x} deviceId=0x{:04x} "
						"driverVersion=0x{:08x} handle={}",
						i, properties.deviceName, PhysicalDeviceTypeName_(properties.deviceType), properties.vendorID,
						properties.deviceID, properties.driverVersion, static_cast<void*>(physicalDevice));
				} else {
					Log(util::log::Level::Debug,
						"physical device [{}] handle={} (vkGetPhysicalDeviceProperties unavailable)", i,
						static_cast<void*>(physicalDevice));
				}
			}
			const std::lock_guard lock(gMutex_);
			for (uint32_t i = 0; i < *pPhysicalDeviceCount; ++i) {
				gPhysicalDevices_[DispatchKey_(pPhysicalDevices[i])] = instance;
			}
		}
	}
	return result;
}

/// Intercepts vkCreateDevice: advances loader chain, caches device dispatch and loader data callback. [dispatch]
VKAPI_ATTR VkResult VKAPI_CALL LayerCreateDevice_(VkPhysicalDevice physicalDevice,
												  const VkDeviceCreateInfo* pCreateInfo,
												  const VkAllocationCallbacks* pAllocator, VkDevice* pDevice)
{
	if (pCreateInfo == nullptr || pDevice == nullptr) {
		Log(util::log::Level::Error, "LayerCreateDevice_: pCreateInfo or pDevice is null");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	VkLayerDeviceCreateInfo* pLinkInfo = FindInChain_<VkLayerDeviceCreateInfo>(
		pCreateInfo->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LAYER_LINK_INFO);
	if (pLinkInfo == nullptr || pLinkInfo->u.pLayerInfo == nullptr) {
		Log(util::log::Level::Error, "LayerCreateDevice_: missing VK_LAYER_LINK_INFO in pNext chain");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	const auto nextGipa = pLinkInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	const auto nextGdpa = pLinkInfo->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	pLinkInfo->u.pLayerInfo = pLinkInfo->u.pLayerInfo->pNext;

	auto pfnCreateDevice = reinterpret_cast<PFN_vkCreateDevice>(nextGipa(VK_NULL_HANDLE, "vkCreateDevice"));
	if (pfnCreateDevice == nullptr) {
		// Resolve instance dispatch via physical-device → instance mapping from enumeration.
		InstanceDispatch instDispatch{};
		{
			const std::lock_guard lock(gMutex_);
			if (auto physicalIt = gPhysicalDevices_.find(DispatchKey_(physicalDevice));
				physicalIt != gPhysicalDevices_.end()) {
				if (auto instanceIt = gInstances_.find(DispatchKey_(physicalIt->second));
					instanceIt != gInstances_.end()) {
					instDispatch = instanceIt->second;
				}
			}
		}
		pfnCreateDevice = instDispatch.createDevice;
	}
	if (pfnCreateDevice == nullptr) {
		Log(util::log::Level::Error, "LayerCreateDevice_: could not resolve downstream vkCreateDevice");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	if (const VkResult result = pfnCreateDevice(physicalDevice, pCreateInfo, pAllocator, pDevice);
		result != VK_SUCCESS) {
		Log(util::log::Level::Warn, "LayerCreateDevice_: downstream vkCreateDevice returned {}",
			static_cast<int>(result));
		return result;
	}

	DeviceDispatch dispatch;
	dispatch.getDeviceProcAddr = nextGdpa;
	dispatch.destroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(nextGdpa(*pDevice, "vkDestroyDevice"));
	dispatch.getDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(nextGdpa(*pDevice, "vkGetDeviceQueue"));
	dispatch.getDeviceQueue2 = reinterpret_cast<PFN_vkGetDeviceQueue2>(nextGdpa(*pDevice, "vkGetDeviceQueue2"));
	dispatch.queuePresentKhr = reinterpret_cast<PFN_vkQueuePresentKHR>(nextGdpa(*pDevice, "vkQueuePresentKHR"));

	const std::string deviceName = PhysicalDeviceDisplayName_(physicalDevice);

	const std::lock_guard lock(gMutex_);
	gDevices_[DispatchKey_(*pDevice)] = dispatch;
	if (const auto* pLoaderData = FindInChain_<VkLayerDeviceCreateInfo>(
			pCreateInfo->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LOADER_DATA_CALLBACK);
		pLoaderData != nullptr) {
		gSetDeviceLoaderData_ = pLoaderData->u.pfnSetDeviceLoaderData;
	}
	if (deviceName.empty()) {
		Log(util::log::Level::Info, "VkDevice {} created (pid {}); vkQueuePresentKHR {}, SetDeviceLoaderData {}",
			static_cast<void*>(*pDevice), static_cast<int>(getpid()),
			dispatch.queuePresentKhr != nullptr ? "hooked" : "unavailable",
			gSetDeviceLoaderData_ != nullptr ? "available" : "missing");
	} else {
		Log(util::log::Level::Info,
			"VkDevice {} created on \"{}\" (pid {}); vkQueuePresentKHR {}, SetDeviceLoaderData {}",
			static_cast<void*>(*pDevice), deviceName, static_cast<int>(getpid()),
			dispatch.queuePresentKhr != nullptr ? "hooked" : "unavailable",
			gSetDeviceLoaderData_ != nullptr ? "available" : "missing");
	}
	if (const int eventFd = VulkanEventSocketFd(); eventFd >= 0) {
		timespec activationTs{};
		clock_gettime(CLOCK_MONOTONIC, &activationTs);
		const uint64_t activationNs =
			static_cast<uint64_t>(activationTs.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(activationTs.tv_nsec);
		const vkp::VulkanCaptureIpcMessage activation =
			vkp::MakeCaptureIpcTargetActivationMessage(static_cast<uint32_t>(getpid()), activationNs);
		(void)SendVulkanCaptureIpcMessage_(activation);
	}
	return VK_SUCCESS;
}

/// Forwards destroy and removes device dispatch plus any queue mappings for that device. [dispatch]
VKAPI_ATTR void VKAPI_CALL LayerDestroyDevice_(VkDevice device, const VkAllocationCallbacks* pAllocator)
{
	const auto dispatch = GetDeviceDispatchTable_(device);
	if (dispatch.destroyDevice != nullptr) {
		dispatch.destroyDevice(device, pAllocator);
	} else {
		Log(util::log::Level::Warn, "LayerDestroyDevice_: no downstream dispatch for device {}",
			static_cast<void*>(device));
	}

	const std::lock_guard lock(gMutex_);
	gDevices_.erase(DispatchKey_(device));
	const auto erasedQueues = std::erase_if(gQueues_, [&](const auto& entry) { return entry.second == device; });
	Log(util::log::Level::Debug, "VkDevice {} destroyed, along with {} queue(s)", static_cast<void*>(device),
		erasedQueues);
}

/// Forwards GetDeviceQueue and registers queue → device for present interception. [dispatch]
VKAPI_ATTR void VKAPI_CALL LayerGetDeviceQueue_(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex,
												VkQueue* pQueue)
{
	const auto dispatch = GetDeviceDispatchTable_(device);
	if (dispatch.getDeviceQueue == nullptr) {
		Log(util::log::Level::Warn, "LayerGetDeviceQueue_: missing downstream dispatch for device {}",
			static_cast<void*>(device));
		return;
	}
	dispatch.getDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
	if (pQueue != nullptr && *pQueue != VK_NULL_HANDLE) {
		RegisterDeviceLoaderData_(device, *pQueue, "LayerGetDeviceQueue_");
		const std::lock_guard lock(gMutex_);
		gQueues_[DispatchKey_(*pQueue)] = device;
		Log(util::log::Level::Debug, "VkQueue {} registered for present timing (device {}, family {}, index {})",
			static_cast<void*>(*pQueue), static_cast<void*>(device), queueFamilyIndex, queueIndex);
	}
}

/// Same as LayerGetDeviceQueue_ for the VkDeviceQueueInfo2 entry point. [dispatch]
VKAPI_ATTR void VKAPI_CALL LayerGetDeviceQueue2_(VkDevice device, const VkDeviceQueueInfo2* pQueueInfo, VkQueue* pQueue)
{
	const auto dispatch = GetDeviceDispatchTable_(device);
	if (dispatch.getDeviceQueue2 == nullptr) {
		Log(util::log::Level::Warn, "LayerGetDeviceQueue2_: missing downstream dispatch for device {}",
			static_cast<void*>(device));
		return;
	}
	dispatch.getDeviceQueue2(device, pQueueInfo, pQueue);
	if (pQueue != nullptr && *pQueue != VK_NULL_HANDLE) {
		RegisterDeviceLoaderData_(device, *pQueue, "LayerGetDeviceQueue2_");
		const std::lock_guard lock(gMutex_);
		gQueues_[DispatchKey_(*pQueue)] = device;
		const uint32_t family = pQueueInfo != nullptr ? pQueueInfo->queueFamilyIndex : 0;
		const uint32_t index = pQueueInfo != nullptr ? pQueueInfo->queueIndex : 0;
		Log(util::log::Level::Debug,
			"VkQueue {} registered for present timing (device {}, family {}, index {}, GetDeviceQueue2)",
			static_cast<void*>(*pQueue), static_cast<void*>(device), family, index);
	}
}

/// Times vkQueuePresentKHR and emits one event per swapchain in the present batch. [dispatch]
VKAPI_ATTR VkResult VKAPI_CALL LayerQueuePresentKHR_(VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
{
	// Resolve device dispatch via queue → device mapping from GetDeviceQueue*.
	DeviceDispatch dispatch{};
	{
		const std::lock_guard lock(gMutex_);
		if (auto queueIt = gQueues_.find(DispatchKey_(queue)); queueIt != gQueues_.end()) {
			if (auto deviceIt = gDevices_.find(DispatchKey_(queueIt->second)); deviceIt != gDevices_.end()) {
				dispatch = deviceIt->second;
			}
		}
	}
	if (dispatch.queuePresentKhr == nullptr) {
		Log(util::log::Level::Error, "LayerQueuePresentKHR_: missing downstream dispatch for queue {}",
			static_cast<void*>(queue));
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	struct PendingEmit
	{
		VkSwapchainKHR swapchain = VK_NULL_HANDLE;
		uint32_t imageIndex = 0;
	};
	std::vector<PendingEmit> pending;
	if (pPresentInfo != nullptr) {
		pending.reserve(pPresentInfo->swapchainCount);
		for (uint32_t i = 0; i < pPresentInfo->swapchainCount; ++i) {
			const VkSwapchainKHR swapchain =
				pPresentInfo->pSwapchains != nullptr ? pPresentInfo->pSwapchains[i] : VK_NULL_HANDLE;
			const uint32_t imageIndex = pPresentInfo->pImageIndices != nullptr ? pPresentInfo->pImageIndices[i] : 0;
			pending.push_back(PendingEmit{swapchain, imageIndex});
		}
	}

	// Connect once to the capture parent's abstract present-event socket.
	(void)VulkanEventSocketFd();
	const uint32_t swapchainCount = pPresentInfo != nullptr ? pPresentInfo->swapchainCount : 0;
	if (!gLoggedFirstPresent_.exchange(true)) {
		const int eventFd = VulkanEventSocketFd();
		Log(util::log::Level::Info, "first vkQueuePresentKHR on queue {} (pid {}, swapchains={}, event streaming {})",
			static_cast<void*>(queue), static_cast<int>(getpid()), swapchainCount,
			eventFd >= 0 ? "enabled" : "disabled");
	}
	timespec startTs{};
	clock_gettime(CLOCK_MONOTONIC, &startTs);
	const int64_t startNs =
		static_cast<int64_t>(startTs.tv_sec) * 1'000'000'000LL + static_cast<int64_t>(startTs.tv_nsec);
	const VkResult result = dispatch.queuePresentKhr(queue, pPresentInfo);
	timespec endTs{};
	clock_gettime(CLOCK_MONOTONIC, &endTs);
	const int64_t endNs = static_cast<int64_t>(endTs.tv_sec) * 1'000'000'000LL + static_cast<int64_t>(endTs.tv_nsec);

	for (uint32_t i = 0; i < pending.size(); ++i) {
		const VkResult imageResult =
			(pPresentInfo != nullptr && pPresentInfo->pResults != nullptr) ? pPresentInfo->pResults[i] : result;
		// Send one present sample to the capture parent when connected.
		const int eventFd = VulkanEventSocketFd();
		if (eventFd >= 0) {
			const vkp::VulkanCaptureIpcMessage ipc = vkp::MakeCaptureIpcPresentMessage(
				static_cast<uint32_t>(getpid()), static_cast<uint32_t>(syscall(SYS_gettid)),
				static_cast<uint64_t>(startNs), static_cast<uint64_t>(endNs), reinterpret_cast<uint64_t>(queue),
				reinterpret_cast<uint64_t>(pending[i].swapchain), pending[i].imageIndex,
				static_cast<int32_t>(imageResult));
			(void)SendVulkanCaptureIpcMessage_(ipc);
		}
	}

	return result;
}
} // namespace

namespace pmon::lin::vkp {
using namespace std::string_literals;

PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name);
PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name);

/// Loader negotiation entry: publishes layer proc addr tables and caps interface version.
VkResult VKAPI_CALL NegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* pVersionStruct)
{
	if (pVersionStruct == nullptr) {
		Log(util::log::Level::Error, "vkNegotiateLoaderLayerInterfaceVersion: pVersionStruct is null");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	pVersionStruct->loaderLayerInterfaceVersion = std::min(
		pVersionStruct->loaderLayerInterfaceVersion, static_cast<uint32_t>(CURRENT_LOADER_LAYER_INTERFACE_VERSION));
	pVersionStruct->pfnGetInstanceProcAddr = GetInstanceProcAddr;
	pVersionStruct->pfnGetDeviceProcAddr = GetDeviceProcAddr;
	pVersionStruct->pfnGetPhysicalDeviceProcAddr = nullptr;
	Log(util::log::Level::Info, "PresentMon Vulkan layer loaded (loader interface version {}, pid {})",
		pVersionStruct->loaderLayerInterfaceVersion, static_cast<int>(getpid()));
	return VK_SUCCESS;
}

/// Layer vkGetInstanceProcAddr: intercepts instance/device creation and present, forwards otherwise.
PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name)
{
	if (name == nullptr) {
		Log(util::log::Level::Warn, "vkGetInstanceProcAddr: name is null");
		return nullptr;
	}
	if (name == "vkCreateInstance"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerCreateInstance_);
	}
	if (name == "vkDestroyInstance"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerDestroyInstance_);
	}
	if (name == "vkEnumeratePhysicalDevices"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerEnumeratePhysicalDevices_);
	}
	if (name == "vkCreateDevice"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerCreateDevice_);
	}
	if (name == "vkGetInstanceProcAddr"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(GetInstanceProcAddr);
	}
	if (name == "vkGetDeviceQueue"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerGetDeviceQueue_);
	}
	if (name == "vkGetDeviceQueue2"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerGetDeviceQueue2_);
	}
	if (name == "vkQueuePresentKHR"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerQueuePresentKHR_);
	}
	if (instance != VK_NULL_HANDLE) {
		const auto dispatch = GetInstanceDispatchTable_(instance);
		if (dispatch.getInstanceProcAddr != nullptr) {
			return dispatch.getInstanceProcAddr(instance, name);
		}
	}
	return nullptr;
}

/// Layer vkGetDeviceProcAddr: intercepts queue present and device teardown, forwards otherwise.
PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name)
{
	if (name == nullptr) {
		Log(util::log::Level::Warn, "vkGetDeviceProcAddr: name is null");
		return nullptr;
	}
	if (name == "vkGetDeviceProcAddr"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(GetDeviceProcAddr);
	}
	if (name == "vkDestroyDevice"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerDestroyDevice_);
	}
	if (name == "vkGetDeviceQueue"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerGetDeviceQueue_);
	}
	if (name == "vkGetDeviceQueue2"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerGetDeviceQueue2_);
	}
	if (name == "vkQueuePresentKHR"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(LayerQueuePresentKHR_);
	}
	if (device != VK_NULL_HANDLE) {
		const auto dispatch = GetDeviceDispatchTable_(device);
		if (dispatch.getDeviceProcAddr != nullptr) {
			return dispatch.getDeviceProcAddr(device, name);
		}
	}
	return nullptr;
}

/// ICD export alias for vkCreateInstance (forwards to LayerCreateInstance_).
VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator,
								   VkInstance* pInstance)
{
	return LayerCreateInstance_(pCreateInfo, pAllocator, pInstance);
}

/// ICD export alias for vkCreateDevice (forwards to LayerCreateDevice_).
VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo,
								 const VkAllocationCallbacks* pAllocator, VkDevice* pDevice)
{
	return LayerCreateDevice_(physicalDevice, pCreateInfo, pAllocator, pDevice);
}
} // namespace pmon::lin::vkp
