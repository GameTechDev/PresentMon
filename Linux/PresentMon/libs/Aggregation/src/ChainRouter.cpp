// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/ChainRouter.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <unordered_set>

namespace pmon::lin::agg {
void ChainRouter::SetQueryConsumers(const std::size_t count)
{
	const std::lock_guard lock(mutex_);
	queryConsumers_ = count;
	// Recorded state is only meaningful while something reads it, so an inactive router starts clean.
	if (!ActiveLocked_()) {
		ResetLocked_();
	}
}

void ChainRouter::AcquireLease()
{
	const std::lock_guard lock(mutex_);
	++leases_;
}

void ChainRouter::ReleaseLease()
{
	const std::lock_guard lock(mutex_);
	if (leases_ > 0) {
		--leases_;
	}
	if (!ActiveLocked_()) {
		ResetLocked_();
	}
}

bool ChainRouter::Active() const
{
	const std::lock_guard lock(mutex_);
	return ActiveLocked_();
}

void ChainRouter::SetSelectionWindow(const std::int64_t lengthNs)
{
	if (lengthNs <= 0) {
		throw std::invalid_argument("chain selection window must be positive");
	}
	const std::lock_guard lock(mutex_);
	selectionWindowNs_ = lengthNs;
}

void ChainRouter::SetTransitionListener(TransitionListener listener)
{
	const std::lock_guard lock(mutex_);
	listener_ = std::move(listener);
}

void ChainRouter::OnSwapchainHandle(const msr::GroupId groupId, const std::uint64_t chain,
									const msr::TimestampNs timestampNs)
{
	const std::lock_guard lock(mutex_);
	if (!ActiveLocked_()) {
		return;
	}
	// Group 0 means the event has no group, so it cannot join a chain; it still counts as a present.
	if (groupId.value != 0) {
		chainByGroup_[groupId.value] = chain;
		groupOrder_.push_back(GroupStamp_{.timestampNs = timestampNs, .groupId = groupId.value});
		// Aged out here, not in Advance, so a steady chain cannot grow the map between decisions.
		const auto retentionNs = (std::uint64_t)kGroupRetentionNs;
		const msr::TimestampNs oldestNs{timestampNs.value > retentionNs ? timestampNs.value - retentionNs : 0};
		PruneGroupsLocked_(oldestNs);
	}
	presents_.push_back(Present_{.timestampNs = timestampNs, .chain = chain});
}

std::uint64_t ChainRouter::ChainForGroup(const msr::GroupId groupId) const
{
	const std::lock_guard lock(mutex_);
	const auto it = chainByGroup_.find(groupId.value);
	return it == chainByGroup_.end() ? 0 : it->second;
}

void ChainRouter::Advance(const msr::TimestampNs nowNs)
{
	bool changed = false;
	std::uint64_t previous = 0;
	std::uint64_t chosen = 0;
	TransitionListener listener;
	{
		const std::lock_guard lock(mutex_);
		if (!ActiveLocked_()) {
			return;
		}
		// Decisions only move forward; a time at or before the newest decision is answered from the log.
		if (advanced_ && nowNs.value <= advancedNs_.value) {
			return;
		}
		advanced_ = true;
		advancedNs_ = nowNs;

		// The decision window is [now - N, now). Because `now` only moves forward, presents older than the window
		// start can never count again and are dropped.
		const std::uint64_t window = (std::uint64_t)selectionWindowNs_;
		const msr::TimestampNs windowStartNs{nowNs.value > window ? nowNs.value - window : 0};
		PruneLocked_(windowStartNs);
		chosen = SelectLocked_(windowStartNs, nowNs);
		previous = CurrentLocked_();
		// Only a change is logged; an unchanged chain extends the previous entry implicitly.
		if (chosen != previous) {
			log_.push_back(Transition_{.timestampNs = nowNs, .chain = chosen});
			changed = true;
		}
		TrimLogLocked_(windowStartNs);
		listener = listener_;
	}

	// The listener and the log line run after the lock is released. Two threads advancing at the same moment can
	// notify in either order, which the listener must tolerate.
	if (changed) {
		spdlog::info("chain router: active swap chain changed from {} to {} at {} ns", previous, chosen, nowNs.value);
		if (listener) {
			listener(nowNs, chosen);
		}
	}
}

std::uint64_t ChainRouter::ActiveChainAt(const msr::TimestampNs timestampNs)
{
	// Newer times extend the decision log first. Older times are answered from the log as it stands, which the
	// monotonic guard in Advance makes a no-op.
	Advance(timestampNs);
	const std::lock_guard lock(mutex_);
	if (!ActiveLocked_()) {
		return 0;
	}
	// The chain in force is the newest entry at or before the requested time.
	const auto after = std::upper_bound(
		log_.begin(), log_.end(), timestampNs,
		[](const msr::TimestampNs value, const Transition_& entry) { return value.value < entry.timestampNs.value; });
	if (after == log_.begin()) {
		return 0;
	}
	return std::prev(after)->chain;
}

void ChainRouter::Clear()
{
	const std::lock_guard lock(mutex_);
	ResetLocked_();
}

bool ChainRouter::ActiveLocked_() const { return queryConsumers_ > 0 || leases_ > 0; }

std::uint64_t ChainRouter::CurrentLocked_() const { return log_.empty() ? 0 : log_.back().chain; }

void ChainRouter::ResetLocked_()
{
	advanced_ = false;
	advancedNs_ = msr::TimestampNs{};
	chainByGroup_.clear();
	groupOrder_.clear();
	presents_.clear();
	log_.clear();
}

std::uint64_t ChainRouter::SelectLocked_(const msr::TimestampNs startNs, const msr::TimestampNs endNs) const
{
	// Same rule as Windows FrameMetricsSource::GetSwapChainAddressesInTimestampRange: most presents, ties to the
	// lowest handle.
	std::unordered_map<std::uint64_t, std::uint64_t> counts;
	for (const Present_& present : presents_) {
		if (present.timestampNs.value < startNs.value || present.timestampNs.value >= endNs.value) {
			continue;
		}
		++counts[present.chain];
	}
	std::uint64_t bestChain = 0;
	std::uint64_t bestCount = 0;
	for (const auto& [chain, count] : counts) {
		if (count > bestCount || (count == bestCount && (bestCount == 0 || chain < bestChain))) {
			bestChain = chain;
			bestCount = count;
		}
	}
	return bestCount == 0 ? 0 : bestChain;
}

void ChainRouter::PruneLocked_(const msr::TimestampNs oldestNs)
{
	bool dropped = false;
	while (!presents_.empty() && presents_.front().timestampNs.value < oldestNs.value) {
		presents_.pop_front();
		dropped = true;
	}
	if (!dropped) {
		return;
	}
	// A group whose chain has no retained present is forgotten, so a stale group cannot route raw events.
	std::unordered_set<std::uint64_t> live;
	for (const Present_& present : presents_) {
		live.insert(present.chain);
	}
	std::erase_if(chainByGroup_, [&live](const auto& entry) { return !live.contains(entry.second); });
}

void ChainRouter::PruneGroupsLocked_(const msr::TimestampNs oldestNs)
{
	// Records arrive in time order, so the front holds the oldest mappings. An out-of-order record only delays its
	// own pruning.
	while (!groupOrder_.empty() && groupOrder_.front().timestampNs.value < oldestNs.value) {
		chainByGroup_.erase(groupOrder_.front().groupId);
		groupOrder_.pop_front();
	}
}

void ChainRouter::TrimLogLocked_(const msr::TimestampNs oldestNs)
{
	// The entry before the second one is only needed for times before oldestNs, so it can go.
	while (log_.size() >= 2 && log_[1].timestampNs.value <= oldestNs.value) {
		log_.pop_front();
	}
}
} // namespace pmon::lin::agg
