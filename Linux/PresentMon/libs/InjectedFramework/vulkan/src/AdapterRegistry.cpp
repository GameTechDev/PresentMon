// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/AdapterRegistry.h>

#include <VulkanLayerCore/InterceptTable.h>

#include <InjectedFramework/Log.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>

namespace pmon::lin::vlay {
using namespace util;
namespace rn = std::ranges;

namespace {
/// Observe subscriptions of one command, gathered across adapters before publication.
struct ObserveGroup_
{
	/// The observed command.
	ObserveCommandBase* command = nullptr;
	/// Subscribers per timing (indexed by ObserveTiming), in registration order.
	std::array<std::vector<PendingObserve>, 2> pending{};
};

/// The core intercept row that serves `name`, or null when the core does not own the command.
const InterceptRow* FindCoreRow_(const char* name)
{
	for (const InterceptRow& row : GetInterceptTable()) {
		if (std::strcmp(row.name, name) == 0) {
			return &row;
		}
	}
	return nullptr;
}
} // namespace

bool HookSet::Contains(const HookKey key) const { return rn::contains(keys_, key); }

void HookSet::Add_(const HookKey key)
{
	if (!Contains(key)) {
		keys_.push_back(key);
	}
}

void ReportObserveException(const AdapterRegistry& registry, const std::size_t adapter, const HookKey key,
							const char* what) noexcept
{
	registry.ReportHookException_(adapter, key, what);
}

void ReportUnroutableObserve(const char* command) noexcept
{
	try {
		ifr::Log(log::Level::Error,
				 "observed command {} has no routable device for its first handle: the call returns "
				 "VK_ERROR_INITIALIZATION_FAILED (or nothing) instead of reaching the driver; logged once per command",
				 command);
	} catch (...) {
		// Logging itself failed (allocation); nothing safer to do inside an application's Vulkan call.
	}
}

AdapterRegistry::AdapterRegistry(InjectedModuleComposition composition)
	: AdapterRegistry(std::move(composition.adapters))
{
	report_ = std::move(composition.report);
}

AdapterRegistry::AdapterRegistry(std::vector<std::unique_ptr<IVulkanAdapter>> adapters)
{
	entries_.reserve(adapters.size());
	for (auto& adapter : adapters) {
		if (adapter) {
			std::string name = adapter->Name();
			entries_.push_back(Entry_{.adapter = std::move(adapter), .name = std::move(name)});
		}
	}

	// Collect subscriptions once; an adapter whose Subscribe throws stays installed but receives no hooks.
	std::vector<ObserveGroup_> observeGroups;
	for (std::size_t index = 0; index < entries_.size(); ++index) {
		HookSet hooks;
		try {
			entries_[index].adapter->Subscribe(hooks);
		} catch (const std::exception& e) {
			ReportHookException_(index, nullptr, e.what());
			continue;
		} catch (...) {
			ReportHookException_(index, nullptr, nullptr);
			continue;
		}
		for (const HookKey key : hooks.Keys()) {
			AddSubscriber_(key, index);
		}
		for (const ObserveSubscription& subscription : hooks.ObserveSubscriptions()) {
			const InterceptRow* core = FindCoreRow_(subscription.command->name);
			if (core != nullptr && !core->coreObservable) {
				ifr::Log(log::Level::Error,
						 "layer adapter '{}' observes {}, which the core owns and does not expose to observers: "
						 "subscription dropped",
						 entries_[index].name, subscription.command->name);
				continue;
			}
			auto group = rn::find(observeGroups, subscription.command, &ObserveGroup_::command);
			if (group == observeGroups.end()) {
				observeGroups.push_back(ObserveGroup_{.command = subscription.command});
				group = std::prev(observeGroups.end());
			}
			group->pending[(std::size_t)subscription.timing].push_back(PendingObserve{
				.adapter = index,
				.instruments = subscription.instruments,
				.handler = subscription.handler,
			});
		}
	}

	// Observe rows are sorted by name and reserved up front: row spans point into observeHooks_, so it must not grow.
	rn::sort(observeGroups, [](const ObserveGroup_& lhs, const ObserveGroup_& rhs) {
		return std::strcmp(lhs.command->name, rhs.command->name) < 0;
	});
	observeRows_.reserve(observeGroups.size());
	observeHooks_.reserve(observeGroups.size());
	for (const ObserveGroup_& group : observeGroups) {
		// A core-observable command keeps its core row (the core detour runs the observers), so it gets no observe row.
		const InterceptRow* core = FindCoreRow_(group.command->name);
		if (core == nullptr) {
			observeHooks_.push_back(
				{group.command->Key(ObserveTiming::Before), group.command->Key(ObserveTiming::After)});
			observeRows_.push_back(InterceptRow{
				.name = group.command->name,
				.detour = group.command->detour,
				.scope = InterceptScope::Device,
				.coreRequired = false,
				.hooks = observeHooks_.back(),
				.observe = true,
			});
		}
		for (std::size_t timing = 0; timing < group.pending.size(); ++timing) {
			const std::vector<PendingObserve>& pending = group.pending[timing];
			if (pending.empty()) {
				continue;
			}
			const auto observeTiming = (ObserveTiming)timing;
			const HookKey key = group.command->Key(observeTiming);
			std::shared_ptr<const void> owner = group.command->Publish(*this, observeTiming, pending);
			publications_.push_back(Publication_{
				.command = group.command,
				.timing = observeTiming,
				.list = owner.get(),
			});
			owners_.push_back(std::move(owner));
			for (const PendingObserve& subscriber : pending) {
				AddSubscriber_(key, subscriber.adapter, subscriber.instruments);
			}
		}
	}
}

AdapterRegistry::~AdapterRegistry()
{
	for (const Publication_& publication : publications_) {
		publication.command->Retract(publication.timing, publication.list);
	}
}

bool AdapterRegistry::IsAnySubscribed(const std::span<const HookKey> keys) const
{
	return rn::any_of(keys, [&](const HookKey key) { return IsSubscribed(key); });
}

const InterceptRow* AdapterRegistry::FindObserveRow(const char* name) const
{
	for (const InterceptRow& row : observeRows_) {
		if (std::strcmp(row.name, name) == 0) {
			return &row;
		}
	}
	return nullptr;
}

const AdapterRegistry::HookSubscribers* AdapterRegistry::Find_(const HookKey key) const
{
	// A handful of hooks: a linear scan beats hashing on the present path.
	for (const HookSubscribers& subscribers : subscriptions_) {
		if (subscribers.key == key) {
			return &subscribers;
		}
	}
	return nullptr;
}

void AdapterRegistry::AddSubscriber_(const HookKey key, const std::size_t index, const bool instruments)
{
	auto it = rn::find(subscriptions_, key, &HookSubscribers::key);
	if (it == subscriptions_.end()) {
		subscriptions_.push_back(HookSubscribers{.key = key});
		it = std::prev(subscriptions_.end());
	}
	it->adapterIndices.push_back(index);
	if (instruments) {
		it->instrumenterIndices.push_back(index);
	}
}

uint64_t AdapterRegistry::ExceptionCount(const std::size_t adapterIndex, const HookKey hook) const
{
	const std::lock_guard lock(exceptionMutex_);
	const auto it = rn::find_if(exceptionCounts_, [&](const ExceptionCount_& entry) {
		return entry.adapterIndex == adapterIndex && entry.hook == hook;
	});
	return it != exceptionCounts_.end() ? it->count : 0;
}

void AdapterRegistry::ReportHookException_(const std::size_t adapterIndex, const HookKey hook,
										   const char* what) const noexcept
{
	try {
		// Count under the lock, log after releasing it.
		uint64_t occurrence = 0;
		{
			const std::lock_guard lock(exceptionMutex_);
			auto it = rn::find_if(exceptionCounts_, [&](const ExceptionCount_& entry) {
				return entry.adapterIndex == adapterIndex && entry.hook == hook;
			});
			if (it == exceptionCounts_.end()) {
				exceptionCounts_.push_back(ExceptionCount_{.adapterIndex = adapterIndex, .hook = hook, .count = 0});
				it = std::prev(exceptionCounts_.end());
			}
			occurrence = ++it->count;
		}
		if (!std::has_single_bit(occurrence)) {
			return;
		}
		const std::string& adapter = entries_[adapterIndex].name;
		const std::string hookName = hook != nullptr ? hook->name() : std::string("Subscribe");
		const char* const message = what != nullptr ? what : "non-standard exception";
		ifr::LogEvent(log::Level::Error, diag::kAdapterException,
					  diag::LogFields{}
						  .Add("adapter", adapter)
						  .Add("hook", hookName)
						  .Add("what", message)
						  .Add("occurrence", occurrence),
					  "layer adapter '{}' threw from {} (occurrence {}; repeats logged at powers of two): {}", adapter,
					  hookName, occurrence, message);
	} catch (...) {
		// Logging itself failed (allocation); nothing safer to do inside an application's Vulkan call.
	}
}
} // namespace pmon::lin::vlay
