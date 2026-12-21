// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/InterceptTable.h>

#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerEntrypoints.h>

#include <array>
#include <cstring>
#include <type_traits>

namespace pmon::lin::vlay {
namespace {
using F = IVulkanAdapter;
using D = VkuDeviceDispatchTable;

constexpr std::array<HookKey, 0> kNoHooks{};
constexpr std::array kDeviceCreateHooks{HookKeyOf<&F::MutateDeviceCreateInfo>(),
										HookKeyOf<&F::LifecycleDeviceCreated>()};
constexpr std::array kDeviceDestroyHooks{HookKeyOf<&F::LifecycleDeviceDestroying>()};
// Present observers (QueuePresentKHR Before/After) need the queue and swapchain identity the core tracks for the
// present, so their keys sit with the present hooks; vkGetDeviceQueue serves the queue identity.
constexpr std::array kPresentHooks{HookKeyOf<&F::MutatePresentTargetComplete>(),
								   HookKeyOf<&F::MutatePresentAugment>(),
								   HookKeyOf<&F::MutatePresentRenderAugmentation>(),
								   HookKeyOf<&F::MutatePresentComposed>(),
								   ObserveKeyOf<&D::QueuePresentKHR, ObserveTiming::Before>(),
								   ObserveKeyOf<&D::QueuePresentKHR, ObserveTiming::After>()};
// Swapchain identity backs present serials, so present hooks need swapchain tracking too. The create and destroy rows
// also enable for observers of their own commands (the core detour runs them).
constexpr std::array kSwapchainHooks{HookKeyOf<&F::MutateSwapchainCreateInfo>(),
									 HookKeyOf<&F::LifecycleSwapchainDestroying>(),
									 HookKeyOf<&F::MutatePresentTargetComplete>(),
									 HookKeyOf<&F::MutatePresentAugment>(),
									 HookKeyOf<&F::MutatePresentRenderAugmentation>(),
									 HookKeyOf<&F::MutatePresentComposed>(),
									 ObserveKeyOf<&D::CreateSwapchainKHR, ObserveTiming::Before>(),
									 ObserveKeyOf<&D::CreateSwapchainKHR, ObserveTiming::After>(),
									 ObserveKeyOf<&D::DestroySwapchainKHR, ObserveTiming::Before>(),
									 ObserveKeyOf<&D::DestroySwapchainKHR, ObserveTiming::After>(),
									 ObserveKeyOf<&D::QueuePresentKHR, ObserveTiming::Before>(),
									 ObserveKeyOf<&D::QueuePresentKHR, ObserveTiming::After>()};
} // namespace

// Two kinds of row. Core: a detour defined under src/detours/ plus a row in kInterceptTable below, declared here from
// the Vulkan PFN type so a signature mismatch is a link error. Observe: a device command an adapter observes through
// HookSet::Before/After that the core does not own; the installed AdapterRegistry owns those rows
// (AdapterRegistry::ObserveRows). A core row marked coreObservable also takes observers, which its detour runs.
#define PMON_VLAY_DECLARE_DETOUR(name) std::remove_pointer_t<PFN_vk##name> Detour##name
PMON_VLAY_DECLARE_DETOUR(CreateInstance);
PMON_VLAY_DECLARE_DETOUR(DestroyInstance);
PMON_VLAY_DECLARE_DETOUR(EnumeratePhysicalDevices);
PMON_VLAY_DECLARE_DETOUR(EnumeratePhysicalDeviceGroups);
PMON_VLAY_DECLARE_DETOUR(EnumeratePhysicalDeviceGroupsKHR);
PMON_VLAY_DECLARE_DETOUR(CreateDevice);
PMON_VLAY_DECLARE_DETOUR(DestroyDevice);
PMON_VLAY_DECLARE_DETOUR(GetDeviceQueue);
PMON_VLAY_DECLARE_DETOUR(GetDeviceQueue2);
PMON_VLAY_DECLARE_DETOUR(CreateSwapchainKHR);
PMON_VLAY_DECLARE_DETOUR(DestroySwapchainKHR);
PMON_VLAY_DECLARE_DETOUR(QueuePresentKHR);
#undef PMON_VLAY_DECLARE_DETOUR

namespace {
using enum InterceptScope;

constexpr std::array kInterceptTable{
	InterceptRow{"vkGetInstanceProcAddr", &DetourAsVoidFunction<GetInstanceProcAddr>, Global, true, kNoHooks},
	InterceptRow{"vkGetDeviceProcAddr", &DetourAsVoidFunction<GetDeviceProcAddr>, Device, true, kNoHooks},
	InterceptRow{"vkCreateInstance", &DetourAsVoidFunction<DetourCreateInstance>, Global, true, kNoHooks},
	InterceptRow{"vkDestroyInstance", &DetourAsVoidFunction<DetourDestroyInstance>, Instance, true, kNoHooks},
	InterceptRow{"vkEnumeratePhysicalDevices", &DetourAsVoidFunction<DetourEnumeratePhysicalDevices>, Instance, true,
				 kNoHooks},
	// Every enumeration path routes physical devices to their instance, so vkCreateDevice finds the parent.
	InterceptRow{"vkEnumeratePhysicalDeviceGroups", &DetourAsVoidFunction<DetourEnumeratePhysicalDeviceGroups>,
				 Instance, true, kNoHooks},
	InterceptRow{"vkEnumeratePhysicalDeviceGroupsKHR", &DetourAsVoidFunction<DetourEnumeratePhysicalDeviceGroupsKHR>,
				 Instance, true, kNoHooks},
	InterceptRow{"vkCreateDevice", &DetourAsVoidFunction<DetourCreateDevice>, Instance, true, kDeviceCreateHooks},
	InterceptRow{"vkDestroyDevice", &DetourAsVoidFunction<DetourDestroyDevice>, Device, true, kDeviceDestroyHooks},
	// Queue routing, swapchain identity, and the present serve every adapter that subscribes a present-stage hook.
	InterceptRow{"vkGetDeviceQueue", &DetourAsVoidFunction<DetourGetDeviceQueue>, Device, false, kPresentHooks},
	InterceptRow{"vkGetDeviceQueue2", &DetourAsVoidFunction<DetourGetDeviceQueue2>, Device, false, kPresentHooks},
	// Observable core commands: the core detour routes the call and runs the observers
	// (ObserveCommand::RunBefore/After).
	InterceptRow{.name = "vkCreateSwapchainKHR",
				 .detour = &DetourAsVoidFunction<DetourCreateSwapchainKHR>,
				 .scope = Device,
				 .hooks = kSwapchainHooks,
				 .coreObservable = true},
	InterceptRow{.name = "vkDestroySwapchainKHR",
				 .detour = &DetourAsVoidFunction<DetourDestroySwapchainKHR>,
				 .scope = Device,
				 .hooks = kSwapchainHooks,
				 .coreObservable = true},
	InterceptRow{.name = "vkQueuePresentKHR",
				 .detour = &DetourAsVoidFunction<DetourQueuePresentKHR>,
				 .scope = Device,
				 .hooks = kPresentHooks,
				 .coreObservable = true},
};
} // namespace

const char* InterceptScopeToken(const InterceptScope scope)
{
	switch (scope) {
	case InterceptScope::Global:
		return "global";
	case InterceptScope::Instance:
		return "instance";
	case InterceptScope::Device:
		return "device";
	}
	return "unknown";
}

std::span<const InterceptRow> GetInterceptTable() { return kInterceptTable; }

const InterceptRow* FindInterceptRow(const char* name, const AdapterRegistry* registry)
{
	for (const InterceptRow& row : kInterceptTable) {
		// Loader-provided C string against table C strings: strcmp avoids building a std::string per lookup.
		if (std::strcmp(row.name, name) == 0) {
			return &row;
		}
	}
	return registry != nullptr ? registry->FindObserveRow(name) : nullptr;
}

bool IsInterceptSubscribed(const InterceptRow& row, const AdapterRegistry* registry)
{
	return registry != nullptr && registry->IsAnySubscribed(row.hooks);
}

bool IsInterceptEnabled(const InterceptRow& row, const AdapterRegistry* registry)
{
	return row.coreRequired || IsInterceptSubscribed(row, registry);
}
} // namespace pmon::lin::vlay
