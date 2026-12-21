// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>

namespace pmon::lin::agg {
/** Central active swap chain decision for the aggregation layer.
 *
 * `#swapchain_handle` events carry a group id, the chain, and the present timestamp. The router keeps the
 * group-to-chain join and scores chains by presents in the fixed window `[now - N, now)` with the Windows
 * `FrameMetricsSource` rule (most presents, ties to the lowest handle, no hysteresis). Each change is written to
 * an append-only transition log, and a logged decision never changes, so `ActiveChainAt` gives the same answer for
 * a given time whichever caller asks first. The router only records while it has a consumer: a registered query
 * with frame-participation elements, or a lease. Thread-safe. The transition listener must not call back into the
 * router or the query engine. */
class ChainRouter
{
public:
	/// Called after a chain change is logged, with the change time and the new chain (0 when none is in the window).
	using TransitionListener = std::function<void(msr::TimestampNs, std::uint64_t)>;

	/// Sets how many registered queries need chain routing; the router is active while this or the lease count is
	/// nonzero, and drops all recorded state when it becomes inactive.
	void SetQueryConsumers(std::size_t count);
	/// Adds one lease that keeps the router active without a registered query (for example the raw frame-time path).
	void AcquireLease();
	/// Releases one lease taken by AcquireLease; extra releases are ignored.
	void ReleaseLease();
	/// True while at least one query consumer or lease is held.
	[[nodiscard]] bool Active() const;
	/// Sets the selection window length N in nanoseconds; throws std::invalid_argument unless it is positive.
	void SetSelectionWindow(std::int64_t lengthNs);
	/// Installs the listener that receives each logged chain change; replaces any previous listener.
	void SetTransitionListener(TransitionListener listener);
	/// Records one `#swapchain_handle` event for `groupId`; ignored while the router is inactive. Group 0 is
	/// recorded as a present but never joined to a chain.
	void OnSwapchainHandle(msr::GroupId groupId, std::uint64_t chain, msr::TimestampNs timestampNs);
	/// Chain last reported for `groupId`; 0 when unknown.
	[[nodiscard]] std::uint64_t ChainForGroup(msr::GroupId groupId) const;
	/// Decides the chain at `nowNs` from presents in `[nowNs - N, nowNs)` and logs a change if there is one. Calls
	/// with a time at or before the last decided time do nothing, so decisions never move backwards.
	void Advance(msr::TimestampNs nowNs);
	/// Chain in force at `timestampNs`: advances to that time first if it is newer than the last decision. Returns 0
	/// when inactive, before any chain was selected, or for times older than the retained log.
	[[nodiscard]] std::uint64_t ActiveChainAt(msr::TimestampNs timestampNs);
	/// Forgets all recorded presents, group mappings, and decisions. Consumer and lease counts are kept.
	void Clear();
private:
	/// Default selection window N: 500 ms, the window that the overlay's readouts use today.
	static constexpr std::int64_t kDefaultSelectionWindowNs = 500'000'000;
	/// How long a group-to-chain mapping is kept regardless of its chain. Covers the frame collector's 1.5 s hold so
	/// late frame events of a present still join their chain, and bounds the map for a steady chain.
	static constexpr std::int64_t kGroupRetentionNs = 2'000'000'000;

	/// One present of a swap chain, as reported by `#swapchain_handle`.
	struct Present_
	{
		/// Present timestamp.
		msr::TimestampNs timestampNs{};
		/// Swap chain handle of the present.
		std::uint64_t chain = 0;
	};

	/// One recorded group mapping, kept so it can be aged out.
	struct GroupStamp_
	{
		/// Present timestamp the mapping was recorded with.
		msr::TimestampNs timestampNs{};
		/// Group id whose mapping this is.
		std::uint32_t groupId = 0;
	};

	/// One logged decision: from `timestampNs` on, `chain` is active until the next entry.
	struct Transition_
	{
		/// Time the decision was made.
		msr::TimestampNs timestampNs{};
		/// Chain selected at that time; 0 when no chain has presents in the window.
		std::uint64_t chain = 0;
	};

	/// True when at least one consumer or lease is held. Caller must hold mutex_.
	[[nodiscard]] bool ActiveLocked_() const;
	/// Chain of the newest logged decision, or 0 before any decision. Caller must hold mutex_.
	[[nodiscard]] std::uint64_t CurrentLocked_() const;
	/// Clears all recorded state but keeps the consumer and lease counts. Caller must hold mutex_.
	void ResetLocked_();
	/// Most presents in `[startNs, endNs)`, ties to the lowest handle; 0 when none. Caller must hold mutex_.
	[[nodiscard]] std::uint64_t SelectLocked_(msr::TimestampNs startNs, msr::TimestampNs endNs) const;
	/// Drops presents older than `oldestNs` and group mappings whose chain has no present left. Caller must hold
	/// mutex_.
	void PruneLocked_(msr::TimestampNs oldestNs);
	/// Drops group mappings recorded before `oldestNs`, whatever their chain. Caller must hold mutex_.
	void PruneGroupsLocked_(msr::TimestampNs oldestNs);
	/// Drops log entries that no lookup at or after `oldestNs` can need. Caller must hold mutex_.
	void TrimLogLocked_(msr::TimestampNs oldestNs);

	/// Guards every member below. Locked briefly; the listener is always called after it is released.
	mutable std::mutex mutex_;
	/// Selection window length N in nanoseconds.
	std::int64_t selectionWindowNs_ = kDefaultSelectionWindowNs;
	/// Registered queries that have frame-participation elements.
	std::size_t queryConsumers_ = 0;
	/// Leases held without a registered query.
	std::size_t leases_ = 0;
	/// False until the first decision after the state was last reset.
	bool advanced_ = false;
	/// Time of the newest decision; only meaningful when advanced_ is true.
	msr::TimestampNs advancedNs_{};
	/// Group id to the chain last reported for that group.
	std::unordered_map<std::uint32_t, std::uint64_t> chainByGroup_;
	/// Group ids in the order their mappings were recorded, with the record time; pruned from the front by age so
	/// chainByGroup_ stays bounded while a chain keeps presenting.
	std::deque<GroupStamp_> groupOrder_;
	/// Presents in arrival order; pruned from the front as the window moves forward.
	std::deque<Present_> presents_;
	/// Append-only decisions in time order; the newest entry is the current chain.
	std::deque<Transition_> log_;
	/// Receives each logged change; may be empty.
	TransitionListener listener_;
};
} // namespace pmon::lin::agg
