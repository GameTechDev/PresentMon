// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/InterceptRow.h>
#include <VulkanLayerCore/Observe.h>

#include <InjectedFramework/FrameworkConfig.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace pmon::lin::vlay {
/// Order in which a fan-out visits a hook's subscribers.
enum class FanOutOrder : uint8_t
{
	/// Registration order: creation, edit, and before hooks.
	Registration,
	/// Reverse registration order: teardown and after hooks.
	Reverse,
};

/// What the composition root installs into the Vulkan core.
struct InjectedModuleComposition
{
	/// Vulkan adapters in hook order (the module table order).
	std::vector<std::unique_ptr<IVulkanAdapter>> adapters;
	/// Module table outcome reported by framework.describe.
	ifr::CompositionReport report;
};

/// Immutable composed layer: the adapters plus one subscriber list per hook (built from each adapter's
/// `Subscribe` at construction), the observe lists of the device commands adapters observe, and the module report.
/// One templated fan-out replaces per-hook notify methods; a throwing adapter is logged and skipped so one concern
/// can never break the application or the other adapters.
class AdapterRegistry
{
public:
	/// Subscribers of one hook, as indices into the registration order.
	struct HookSubscribers
	{
		/// Hook identity.
		HookKey key = nullptr;
		/// Subscribing adapters in registration order.
		std::vector<std::size_t> adapterIndices{};
		/// The subscribers of `adapterIndices` that are instrument handlers, in registration order. Empty
		/// for plain hooks and for observe hooks no adapter records into.
		std::vector<std::size_t> instrumenterIndices{};
	};

	/// Takes ownership of `adapters` in registration order (null entries are dropped) and collects subscriptions.
	explicit AdapterRegistry(std::vector<std::unique_ptr<IVulkanAdapter>> adapters);
	/// Takes the composition's adapters and report.
	explicit AdapterRegistry(InjectedModuleComposition composition);
	/// Retracts the observe lists this registry published, so no detour reaches them after this returns. Only safe
	/// while no detour is running (the composition is replaced between Vulkan calls, see
	/// InstallInjectedModuleComposition).
	~AdapterRegistry();

	AdapterRegistry(const AdapterRegistry&) = delete;
	AdapterRegistry& operator=(const AdapterRegistry&) = delete;

	/// Module table outcome for framework.describe.
	[[nodiscard]] const ifr::CompositionReport& Report() const { return report_; }

	/// Number of installed adapters.
	[[nodiscard]] std::size_t AdapterCount() const { return entries_.size(); }
	/// Name of the adapter at registration index `index`.
	[[nodiscard]] const std::string& AdapterName(std::size_t index) const { return entries_.at(index).name; }
	/// True when at least one adapter subscribed `key`.
	[[nodiscard]] bool IsSubscribed(HookKey key) const { return Find_(key) != nullptr; }
	/// True when at least one adapter subscribed any of `keys`.
	[[nodiscard]] bool IsAnySubscribed(std::span<const HookKey> keys) const;
	/// Hooks with at least one subscriber, in first-subscription order.
	[[nodiscard]] const std::vector<HookSubscribers>& Subscriptions() const { return subscriptions_; }
	/// Observe rows: one per device command some adapter observes, sorted by name. Each row lists both timing keys.
	[[nodiscard]] std::span<const InterceptRow> ObserveRows() const { return observeRows_; }
	/// Observe row for `name`, or null when no adapter observes that command.
	[[nodiscard]] const InterceptRow* FindObserveRow(const char* name) const;

	/// Calls `fn(adapter, featureName)` for every subscriber of `Hook` in `order`, isolating exceptions.
	template <auto Hook, typename Fn>
	void ForEachSubscriber(Fn&& fn, const FanOutOrder order) const noexcept
	{
		const HookSubscribers* pSubscribers = Find_(HookKeyOf<Hook>());
		if (pSubscribers == nullptr) {
			return;
		}
		const auto invoke = [&](const std::size_t index) {
			const Entry_& entry = entries_[index];
			try {
				fn(*entry.adapter, entry.name);
			} catch (const std::exception& e) {
				ReportHookException_(index, HookKeyOf<Hook>(), e.what());
			} catch (...) {
				ReportHookException_(index, HookKeyOf<Hook>(), nullptr);
			}
		};
		if (order == FanOutOrder::Registration) {
			for (const std::size_t index : pSubscribers->adapterIndices) {
				invoke(index);
			}
		} else {
			for (auto it = pSubscribers->adapterIndices.rbegin(); it != pSubscribers->adapterIndices.rend(); ++it) {
				invoke(*it);
			}
		}
	}

	/// Calls the member function `Hook` with `args` on every subscriber in `order`.
	template <auto Hook, typename... Args>
	void Dispatch(const FanOutOrder order, Args&&... args) const noexcept
	{
		ForEachSubscriber<Hook>([&](IVulkanAdapter& adapter, const std::string&) { (adapter.*Hook)(args...); }, order);
	}

	/// Exceptions the adapter at `adapterIndex` has thrown from `hook` so far (`hook` null: from Subscribe).
	[[nodiscard]] uint64_t ExceptionCount(std::size_t adapterIndex, HookKey hook) const;
private:
	friend void ReportObserveException(const AdapterRegistry& registry, std::size_t adapter, HookKey key,
									   const char* what) noexcept;

	/// One installed adapter and its cached name.
	struct Entry_
	{
		/// Owned adapter.
		std::unique_ptr<IVulkanAdapter> adapter;
		/// `adapter->Name()` captured at construction.
		std::string name;
	};

	/// Throw count of one (adapter, hook) pair.
	struct ExceptionCount_
	{
		/// Registration index of the adapter.
		std::size_t adapterIndex = 0;
		/// Hook it threw from (null: Subscribe).
		HookKey hook = nullptr;
		/// Throws so far.
		uint64_t count = 0;
	};

	/// One published observe list: which command and timing it serves, and where it is stored.
	struct Publication_
	{
		/// The observed command.
		ObserveCommandBase* command = nullptr;
		/// Timing of the list.
		ObserveTiming timing = ObserveTiming::Before;
		/// The published list (the owner in owners_ keeps it alive).
		const void* list = nullptr;
	};

	/// Subscriber list for `key`, or null when nobody subscribed it.
	[[nodiscard]] const HookSubscribers* Find_(HookKey key) const;
	/// Records `index` as a subscriber of `key` (first subscription creates the list); `instruments` marks an
	/// instrument subscriber, which is also listed in instrumenterIndices.
	void AddSubscriber_(HookKey key, std::size_t index, bool instruments = false);
	/// Counts a hook exception and logs it as `adapter.exception` on the 1st, 2nd, 4th, 8th, ... occurrence
	/// per (adapter, hook): an adapter that throws every frame stays subscribed (its teardown hooks must still
	/// run) but cannot flood the log. `what` is null for non-standard exceptions.
	void ReportHookException_(std::size_t adapterIndex, HookKey hook, const char* what) const noexcept;

	/// Installed adapters in registration order.
	std::vector<Entry_> entries_;
	/// Module table outcome.
	ifr::CompositionReport report_;
	/// Per-hook subscribers, only for hooks with at least one subscriber.
	std::vector<HookSubscribers> subscriptions_;
	/// Observe rows, sorted by name. Reserved before filling so the row spans in them stay valid.
	std::vector<InterceptRow> observeRows_;
	/// Hook keys (Before, After) of each observe row; the rows' `hooks` spans point here.
	std::vector<std::array<HookKey, 2>> observeHooks_;
	/// Owners of the published observe lists (kept alive until the destructor retracts them).
	std::vector<std::shared_ptr<const void>> owners_;
	/// The published observe lists, retracted by the destructor.
	std::vector<Publication_> publications_;
	/// Guards `exceptionCounts_` (exception path only; never held while calling an adapter or logging).
	mutable std::mutex exceptionMutex_;
	/// Throw counts per (adapter, hook) that threw at least once.
	mutable std::vector<ExceptionCount_> exceptionCounts_;
};
} // namespace pmon::lin::vlay
