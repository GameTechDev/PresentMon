// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/HookKey.h>
#include <VulkanLayerCore/Observe.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vulkan_core.h>

#include <functional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace pmon::lin::vlay {
class IVulkanAdapter;

/// Hooks one adapter overrides, declared once at composition (`IVulkanAdapter::Subscribe`). The core invokes an
/// adapter only for hooks it subscribed, and returns downstream function pointers for optional intercepts no
/// adapter needs. Observe subscriptions (Before/After) watch one device command each; see Before and After.
class HookSet
{
public:
	/// Subscribes to `Hook` (spelled `&IVulkanAdapter::Method`); repeated subscriptions are ignored.
	template <auto Hook>
		requires std::is_member_function_pointer_v<decltype(Hook)>
	void Subscribe()
	{
		// `&Derived::Method` would be a different key the core never dispatches.
		static_assert(std::is_same_v<typename detail::HookOwner<decltype(Hook)>::Type, IVulkanAdapter>,
					  "subscribe the base declaration: &IVulkanAdapter::Method");
		Add_(HookKeyOf<Hook>());
	}

	/// Observes the device command `Member` (a VkuDeviceDispatchTable member, e.g. `&VkuDeviceDispatchTable::CmdDraw`)
	/// before the downstream call. `handler` is called as `void(const ObserveContext&, args...)`: the command's
	/// arguments, with pointers to complete types as pointer-to-const. Observe only: a handler gets no downstream
	/// dispatch table and cannot change the arguments, the result, or whether the call happens. Handlers of one command
	/// run in registration order, or in reverse for vkDestroy* and vkFree*. Core facts the call is about (the present
	/// batch, the swapchain) are read through ObserveContext::Present() and ObserveContext::Swapchain(). Subscribing
	/// the same command and timing twice (plain or instrument) throws std::logic_error (the adapter then gets no
	/// hooks). Commands the core owns (InterceptRow::coreObservable) accept observers the same way; other core commands
	/// do not.
	template <auto Member, typename Fn>
		requires ObserveAccepts<Member, ObserveTiming::Before, false, Fn>
	void Before(Fn&& handler)
	{
		SubscribeObserve_<Member, ObserveTiming::Before, false>(std::forward<Fn>(handler));
	}

	/// Observes the device command `Member` after the downstream call returned. For VkResult commands `handler` is
	/// called as `void(const ObserveContext&, VkResult, args...)`; for void commands as `void(const ObserveContext&,
	/// args...)`. Handlers run in reverse registration order. Output handles (for example the buffers of
	/// vkAllocateCommandBuffers) are not yet tagged with the loader dispatch key when the handler runs, so key them by
	/// handle value and take the device from the context, never from DispatchKey. Same duplicate rule as Before.
	template <auto Member, typename Fn>
		requires ObserveAccepts<Member, ObserveTiming::After, false, Fn>
	void After(Fn&& handler)
	{
		SubscribeObserve_<Member, ObserveTiming::After, false>(std::forward<Fn>(handler));
	}

	/// Instrument tier: docs/INJECTED_FRAMEWORK_ARCHITECTURE.md section 7.7 (Observe and instrument).
	/// Records into the device command `Member` before the downstream call, as an instrument handler: `handler` is
	/// called as `void(const InstrumentContext&, args...)`. It records only through `InstrumentContext::Insert` (the
	/// allowlisted commands of kInstrumentCommand, into the observed buffer); it has no dispatch table. Only for
	/// commands whose first argument is a VkCommandBuffer, and not for the (command, timing) pairs of InstrumentDenied.
	/// Instrument rules (documented in the architecture doc, "Observe and instrument"): touch only the buffer being
	/// recorded while it is recording, leave application-visible state unchanged, and never change the outcome. Shares
	/// the duplicate rule of Before.
	template <auto Member, typename Fn>
		requires ObserveAccepts<Member, ObserveTiming::Before, true, Fn>
	void InstrumentBefore(Fn&& handler)
	{
		SubscribeObserve_<Member, ObserveTiming::Before, true>(std::forward<Fn>(handler));
	}

	/// Instrument tier: docs/INJECTED_FRAMEWORK_ARCHITECTURE.md section 7.7 (Observe and instrument).
	/// Records into the device command `Member` after the downstream call returned, as an instrument handler (see
	/// InstrumentBefore for the signature, the restrictions and the rules). For VkResult commands the handler also
	/// takes the result after the context. Shares the duplicate rule of After.
	template <auto Member, typename Fn>
		requires ObserveAccepts<Member, ObserveTiming::After, true, Fn>
	void InstrumentAfter(Fn&& handler)
	{
		SubscribeObserve_<Member, ObserveTiming::After, true>(std::forward<Fn>(handler));
	}

	/// True when `key` was subscribed (plain hooks only; observe subscriptions are listed by ObserveSubscriptions).
	[[nodiscard]] bool Contains(HookKey key) const;
	/// Subscribed plain hooks in subscription order.
	[[nodiscard]] const std::vector<HookKey>& Keys() const { return keys_; }
	/// Observe subscriptions in subscription order.
	[[nodiscard]] const std::vector<ObserveSubscription>& ObserveSubscriptions() const { return observes_; }
private:
	/// Appends `key` unless already present.
	void Add_(HookKey key);

	/// Records one observe subscription of `Member` at `Timing`, plain or instrument (`Instruments`). The constraints
	/// of the public methods (ObserveAccepts) have already been checked by the time this runs.
	template <auto Member, ObserveTiming Timing, bool Instruments, typename Fn>
	void SubscribeObserve_(Fn&& handler)
	{
		static_assert(std::is_same_v<typename detail::MemberOwner<decltype(Member)>::Type, VkuDeviceDispatchTable>,
					  "observe hooks name a VkuDeviceDispatchTable member: &VkuDeviceDispatchTable::Command");
		using Command = ObserveCommand<Member>;
		using H = typename Command::template Handler<Timing, Instruments>;
		ObserveCommandBase& command = Command::Instance();
		for (const ObserveSubscription& existing : observes_) {
			if (existing.command == &command && existing.timing == Timing) {
				throw std::logic_error("duplicate observe subscription: " + std::string(command.name));
			}
		}
		observes_.push_back(ObserveSubscription{
			.command = &command,
			.timing = Timing,
			.instruments = Instruments,
			.handler = std::make_shared<std::function<H>>(std::forward<Fn>(handler)),
		});
	}

	/// Subscribed plain hooks in subscription order (no duplicates).
	std::vector<HookKey> keys_;
	/// Observe subscriptions in subscription order (one per command and timing).
	std::vector<ObserveSubscription> observes_;
};
} // namespace pmon::lin::vlay
