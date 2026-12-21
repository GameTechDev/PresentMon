// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/ChainRouter.h>
#include <Aggregation/QueryTypes.h>

#include <Measurement/IEventSink.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace pmon::lin::agg {
/** Polled query engine: consumers register (stream, stat, window) elements once, then Poll for typed scalars.
 * Frame-participation streams are split by swap chain using `#swapchain_handle` via {@link ChainRouter}. The router
 * decides the active chain once for every reader, so a query's default window only bounds its statistics.
 * Thread-safe. */
class QueryEngine final : public msr::IEventSink
{
public:
	/// Hard cap on retained raw samples and on EMA pending samples, each per series (after retention pruning).
	static constexpr std::size_t kMaxSamplesPerSeries = 65536;

	QueryEngine();
	~QueryEngine() override;
	QueryEngine(const QueryEngine&) = delete;
	QueryEngine& operator=(const QueryEngine&) = delete;

	/// Declares the aggregation binding (kind, participation, hold) for `streamId` before Register/OnEvent.
	void DeclareStream(msr::StreamId streamId, msr::StreamAggregationBinding binding);
	/// Declares that `streamId` is the `#swapchain_handle` stream used for chain selection.
	void SetSwapchainHandleStream(msr::StreamId streamId);
	/// Registers `elements` with `defaultWindow`; throws std::invalid_argument on invalid combinations.
	[[nodiscard]] QueryHandle Register(std::span<const QueryElement> elements, WindowSpec defaultWindow);
	/// Drops a previous registration; no-op for an unknown handle.
	void Unregister(QueryHandle handle);
	/// Evaluates every element of `handle` at `nowNs`.
	[[nodiscard]] QueryResult Poll(QueryHandle handle, msr::TimestampNs nowNs);
	/// Swap chain the frame group `groupId` was presented on; 0 when unknown.
	[[nodiscard]] std::uint64_t ChainForGroup(msr::GroupId groupId) const;
	/// Active swap chain at `timestampNs` as decided by the chain router; 0 when routing is inactive or undecided.
	[[nodiscard]] std::uint64_t ActiveChainAt(msr::TimestampNs timestampNs);
	/// True while the chain router records swap chains (a frame-participation query or a retained lease exists).
	[[nodiscard]] bool ChainRoutingActive() const;
	/// Keeps the chain router active without a registered query (for example the raw frame-time forwarder).
	void RetainChainRouting();
	/// Releases one RetainChainRouting call.
	void ReleaseChainRouting();
	/// Receives each active-chain change decided by the router; called on the thread that made the decision.
	void SetChainTransitionListener(ChainRouter::TransitionListener listener);
	/// Forgets every retained sample and EMA state for a new target. Registrations stay; their series restart empty.
	void Clear();
	/// Diagnostic: raw samples currently retained for `streamId`, summed over its swap chain series.
	[[nodiscard]] std::size_t RetainedSampleCount(msr::StreamId streamId) const;
	/// Diagnostic: EMA samples waiting in pending buffers for `streamId`, summed over its series and EMA states.
	[[nodiscard]] std::size_t RetainedEmaPendingCount(msr::StreamId streamId) const;
	/// Diagnostic: out-of-order EMA samples discarded for `streamId`, summed over its series and EMA states.
	[[nodiscard]] std::uint64_t EmaDiscardedSampleCount(msr::StreamId streamId) const;
	/// Ingests one measurement event.
	void OnEvent(const msr::StreamEvent& event) override;
private:
	/// One retained sample (typed bits plus timestamp).
	struct Sample_
	{
		/// Sample time.
		msr::TimestampNs timestampNs{};
		/// Payload bits interpreted by the series' ScalarKind.
		std::uint64_t bits = 0;
	};

	/// One sample waiting in an EMA pending buffer until it is old enough to fold into the running value.
	struct EmaPending_
	{
		/// Sample time.
		msr::TimestampNs timestampNs{};
		/// Sample value converted to double.
		double value = 0.0;
	};

	/// Identifies one EMA state: elements with the same time constant and offset share it.
	struct EmaConfig_
	{
		/// Time constant in nanoseconds.
		double tauNs = 0.0;
		/// Offset from `now` to the evaluation point in nanoseconds.
		std::int64_t offsetNs = 0;

		[[nodiscard]] friend bool operator==(EmaConfig_, EmaConfig_) = default;
	};

	/// Incremental EMA for one config on one series. Samples are folded on arrival once they are at or
	/// before `newest - offsetNs`; polls only read `ema`.
	struct EmaState_
	{
		/// Config this state serves.
		EmaConfig_ config{};
		/// False until the first sample is folded; that sample sets `ema` directly.
		bool started = false;
		/// Timestamp of the last sample folded into `ema`; only meaningful once `started` is true.
		std::uint64_t lastFoldedNs = 0;
		/// Running EMA value over the folded samples.
		double ema = 0.0;
		/// Samples not yet folded, oldest first. Out-of-order samples are inserted in timestamp order.
		std::deque<EmaPending_> pending;
		/// Samples discarded because they arrived older than `lastFoldedNs`.
		std::uint64_t discardedCount = 0;
	};

	/// One out-of-order EMA sample to log once the locks are released.
	struct EmaDiscard_
	{
		/// Stream the sample arrived on.
		msr::StreamId streamId{};
		/// Swap chain of the series (0 for non-frame streams).
		std::uint64_t chain = 0;
		/// Timestamp of the discarded sample.
		std::uint64_t sampleNs = 0;
		/// Timestamp of the newest folded sample the discarded sample was older than.
		std::uint64_t lastFoldedNs = 0;
		/// Time constant of the EMA state that discarded the sample.
		double tauNs = 0.0;
		/// Offset of the EMA state that discarded the sample.
		std::int64_t offsetNs = 0;
		/// Discards counted for that state so far, including this one.
		std::uint64_t discardedCount = 0;
	};

	/// Per-(stream, chain) ring of samples plus the EMA states that read this stream.
	struct Series_
	{
		/// Stream this series belongs to.
		msr::StreamId streamId{};
		/// Swap chain (0 for non-frame streams).
		std::uint64_t chain = 0;
		/// Declared binding.
		msr::StreamAggregationBinding binding{};
		/// Guards `samples` and `emaStates`.
		mutable std::mutex mutex;
		/// Raw samples newest last; empty when the stream has no window-based element.
		std::vector<Sample_> samples;
		/// One running EMA per distinct config read from this stream.
		std::vector<EmaState_> emaStates;
	};

	/// One registered element with its resolved window.
	struct RegisteredElement_
	{
		/// Original element.
		QueryElement element;
		/// Window in force (default or override).
		WindowSpec window{};
	};

	/// One registration set.
	struct Registration_
	{
		/// Elements in registration order.
		std::vector<RegisteredElement_> elements;
		/// Default window of the set.
		WindowSpec defaultWindow{};
		/// Polls completed for this handle.
		std::uint64_t sequence = 0;
		/// True when at least one element reads a frame-participation stream, so Poll selects a swap chain.
		bool frameParticipation = false;
	};

	/// What the registrations need from one stream: raw retention and the EMA configs to keep running.
	struct StreamPlan_
	{
		/// Largest offset + length over the stream's non-EMA elements; 0 when only EMA elements read it.
		std::int64_t rawRetentionNs = 0;
		/// Distinct EMA configs over the stream's EMA elements.
		std::vector<EmaConfig_> emaConfigs;
	};

	/// Series key: stream value in the high 32 bits when needed; use pair hash.
	struct SeriesKey_
	{
		std::uint32_t streamValue = 0;
		std::uint64_t chain = 0;

		[[nodiscard]] friend bool operator==(SeriesKey_, SeriesKey_) = default;
	};
	struct SeriesKeyHash_
	{
		[[nodiscard]] std::size_t operator()(SeriesKey_ key) const noexcept
		{
			return (std::size_t)key.streamValue * 1315423911u ^ (std::size_t)key.chain;
		}
	};

	/// Validates one element against its stream binding; throws on illegal combinations.
	void ValidateElement_(const QueryElement& element, const msr::StreamAggregationBinding& binding) const;
	/// Rebuilds plans_ from registrations_, updates the chain router's consumer count, then reconciles existing
	/// series with the plans.
	/// Caller must hold mutex_.
	void RebuildPlansLocked_();
	/// Returns or creates the series for (stream, chain); a new series starts the EMA states its plan needs.
	/// Caller must hold mutex_.
	[[nodiscard]] Series_& SeriesFor_(msr::StreamId streamId, std::uint64_t chain);
	/// Makes `series` hold exactly one EMA state per config in `plan`, keeping states whose config is still used.
	/// Caller must hold mutex_.
	void SyncEmaStatesLocked_(Series_& series, const StreamPlan_& plan);
	/// Body of OnEvent; the caller holds `mutex_`. Appends rate-limited EMA discards to `discards`.
	void IngestLocked_(const msr::StreamEvent& event, std::vector<EmaDiscard_>& discards);
	/// Drops samples older than `retentionNs` measured back from the newest sample; zero retention clears all.
	/// Caller must hold mutex_ and series.mutex.
	void PruneSamplesLocked_(Series_& series, std::int64_t retentionNs);
	/// Evaluates one element against `selectedChain` at `nowNs`.
	[[nodiscard]] QueryItem Evaluate_(const RegisteredElement_& element, std::uint64_t selectedChain,
									  msr::TimestampNs nowNs) const;

	/// Guards registrations, bindings, the swapchain stream id, plans, and the series map structure. The chain
	/// router has its own lock and never calls back into the engine, so it may be called under this lock.
	mutable std::mutex mutex_;
	/// StreamId value -> binding.
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings_;
	/// `#swapchain_handle` stream id when set.
	std::optional<msr::StreamId> swapchainStream_;
	/// Next registration handle value.
	std::uint64_t nextHandle_ = 1;
	/// Active registrations.
	std::unordered_map<std::uint64_t, Registration_> registrations_;
	/// Per-stream plans derived from registrations_; rebuilt by RebuildPlansLocked_.
	std::unordered_map<std::uint32_t, StreamPlan_> plans_;
	/// Sample series.
	std::unordered_map<SeriesKey_, std::unique_ptr<Series_>, SeriesKeyHash_> series_;
	/// Central chain decision fed by `#swapchain_handle`; active only while a frame-participation query or a lease
	/// exists.
	ChainRouter router_;
};
} // namespace pmon::lin::agg
