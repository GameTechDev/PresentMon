// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/QueryEngine.h>

#include <Measurement/StreamEvent.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

namespace pmon::lin::agg {
namespace {
/// The first out-of-order EMA discard per state is logged, then every this many discards.
constexpr std::uint64_t kEmaDiscardLogPeriod = 1024;

[[nodiscard]] bool IsNumericKind_(const msr::ScalarKind kind)
{
	return kind == msr::ScalarKind::Double || kind == msr::ScalarKind::Int64 || kind == msr::ScalarKind::UInt64;
}

[[nodiscard]] bool IsOrderableKind_(const msr::ScalarKind kind) { return kind != msr::ScalarKind::Bool; }

[[nodiscard]] bool IsIntegerOrEnum_(const msr::ScalarKind kind)
{
	return kind == msr::ScalarKind::Int64 || kind == msr::ScalarKind::UInt64 || kind == msr::ScalarKind::Enum;
}

/// Weighting of the statistic; statistics without a weighting field are always per-sample.
[[nodiscard]] StatWeighting WeightingOf_(const StatSpec& stat)
{
	if (const auto* mean = std::get_if<MeanStat>(&stat)) {
		return mean->weighting;
	}
	if (const auto* percentile = std::get_if<PercentileStat>(&stat)) {
		return percentile->weighting;
	}
	if (const auto* mode = std::get_if<ModeStat>(&stat)) {
		return mode->weighting;
	}
	return StatWeighting::PerSample;
}

/// Throws when the stream kind cannot feed the statistic.
void ValidateStatKind_(const StatSpec& stat, const msr::ScalarKind kind)
{
	std::visit(
		[kind]<typename T>(const T&) {
			if constexpr (std::is_same_v<T, MeanStat> || std::is_same_v<T, PercentileStat> ||
						  std::is_same_v<T, EmaStat> || std::is_same_v<T, ReciprocalMeanStat>) {
				if (!IsNumericKind_(kind)) {
					throw std::invalid_argument("numeric stat requires a numeric stream");
				}
			} else if constexpr (std::is_same_v<T, MinStat> || std::is_same_v<T, MaxStat>) {
				if (!IsOrderableKind_(kind)) {
					throw std::invalid_argument("Min/Max require an orderable stream kind");
				}
			} else if constexpr (std::is_same_v<T, ModeStat>) {
				if (!IsIntegerOrEnum_(kind)) {
					throw std::invalid_argument("Mode requires an integer or enum stream");
				}
			} else if constexpr (std::is_same_v<T, AnyStat> || std::is_same_v<T, AllStat>) {
				if (kind != msr::ScalarKind::Bool) {
					throw std::invalid_argument("Any/All require a bool stream");
				}
			}
		},
		stat);
}

[[nodiscard]] std::uint64_t BitsFromPayload_(const msr::StreamPayload& payload, const msr::ScalarKind kind)
{
	switch (kind) {
	case msr::ScalarKind::Double:
		{
			const std::optional<double> scalar = msr::StreamPayloadAsDouble(payload);
			if (!scalar) {
				return 0;
			}
			return std::bit_cast<std::uint64_t>(*scalar);
		}
	case msr::ScalarKind::Int64:
		if (const auto* v = std::get_if<std::int32_t>(&payload)) {
			return (std::uint64_t)(std::int64_t)*v;
		}
		if (const auto* v = std::get_if<std::uint64_t>(&payload)) {
			return (std::uint64_t)(std::int64_t)*v;
		}
		if (const auto* v = std::get_if<std::uint32_t>(&payload)) {
			return (std::uint64_t)(std::int64_t)*v;
		}
		return 0;
	case msr::ScalarKind::UInt64:
		if (const auto* v = std::get_if<std::uint64_t>(&payload)) {
			return *v;
		}
		if (const auto* v = std::get_if<std::uint32_t>(&payload)) {
			return *v;
		}
		if (const auto* v = std::get_if<std::int32_t>(&payload)) {
			return (std::uint64_t)*v;
		}
		return 0;
	case msr::ScalarKind::Bool:
		if (const auto* v = std::get_if<std::uint32_t>(&payload)) {
			return *v != 0 ? 1 : 0;
		}
		if (const auto* v = std::get_if<std::uint64_t>(&payload)) {
			return *v != 0 ? 1 : 0;
		}
		return 0;
	case msr::ScalarKind::Enum:
		if (const auto* v = std::get_if<std::int32_t>(&payload)) {
			return (std::uint64_t)(std::uint32_t)*v;
		}
		return 0;
	}
	return 0;
}

[[nodiscard]] double AsDouble_(const std::uint64_t bits, const msr::ScalarKind kind)
{
	switch (kind) {
	case msr::ScalarKind::Double:
		return std::bit_cast<double>(bits);
	case msr::ScalarKind::Int64:
		return (double)(std::int64_t)bits;
	case msr::ScalarKind::UInt64:
		return (double)bits;
	case msr::ScalarKind::Bool:
		return bits != 0 ? 1.0 : 0.0;
	case msr::ScalarKind::Enum:
		return (double)(std::int32_t)(std::uint32_t)bits;
	}
	return 0.0;
}

[[nodiscard]] QueryValue ValueFromBits_(const std::uint64_t bits, const msr::ScalarKind kind)
{
	switch (kind) {
	case msr::ScalarKind::Double:
		return std::bit_cast<double>(bits);
	case msr::ScalarKind::Int64:
		return (std::int64_t)bits;
	case msr::ScalarKind::UInt64:
		return bits;
	case msr::ScalarKind::Bool:
		return bits != 0;
	case msr::ScalarKind::Enum:
		return (EnumKey)(std::int32_t)(std::uint32_t)bits;
	}
	return std::monostate{};
}
} // namespace

QueryEngine::QueryEngine() = default;
QueryEngine::~QueryEngine() = default;

void QueryEngine::DeclareStream(const msr::StreamId streamId, const msr::StreamAggregationBinding binding)
{
	const std::lock_guard lock(mutex_);
	bindings_[streamId.value] = binding;
}

void QueryEngine::SetSwapchainHandleStream(const msr::StreamId streamId)
{
	const std::lock_guard lock(mutex_);
	swapchainStream_ = streamId;
}

void QueryEngine::ValidateElement_(const QueryElement& element, const msr::StreamAggregationBinding& binding) const
{
	const msr::ScalarKind kind = binding.valueKind;
	const StatSpec& stat = element.stat;
	// TimeHeld is only expressible on statistics that have a weighting field, so no kind check is needed here.
	if (WeightingOf_(stat) == StatWeighting::TimeHeld && !binding.holdSemantics) {
		throw std::invalid_argument("TimeHeld requires holdSemantics on the stream");
	}
	ValidateStatKind_(stat, kind);
	if (const auto* percentile = std::get_if<PercentileStat>(&stat)) {
		if (percentile->fraction < 0.0 || percentile->fraction > 1.0) {
			throw std::invalid_argument("percentile fraction must be in [0, 1]");
		}
	}
	if (const auto* ema = std::get_if<EmaStat>(&stat)) {
		if (!(ema->tauNs > 0.0)) {
			throw std::invalid_argument("EMA tau must be positive");
		}
	}
}

QueryHandle QueryEngine::Register(const std::span<const QueryElement> elements, const WindowSpec defaultWindow)
{
	if (defaultWindow.lengthNs <= 0) {
		throw std::invalid_argument("default window length must be positive");
	}
	const std::lock_guard lock(mutex_);
	Registration_ registration{};
	registration.defaultWindow = defaultWindow;
	registration.elements.reserve(elements.size());
	for (const QueryElement& element : elements) {
		const auto bindingIt = bindings_.find(element.streamId.value);
		if (bindingIt == bindings_.end()) {
			throw std::invalid_argument("stream was not declared");
		}
		ValidateElement_(element, bindingIt->second);
		// Frame-participation elements are the only readers of the chain decision.
		if (bindingIt->second.participation == msr::StreamAggregationParticipation::Frame) {
			registration.frameParticipation = true;
		}
		WindowSpec window = element.window.value_or(defaultWindow);
		// EMA reads only the window offset, so its length is neither validated nor used.
		if (!std::holds_alternative<EmaStat>(element.stat) && window.lengthNs <= 0) {
			throw std::invalid_argument("element window length must be positive");
		}
		registration.elements.push_back(RegisteredElement_{.element = element, .window = window});
	}
	const QueryHandle handle{.value = nextHandle_++};
	registrations_.emplace(handle.value, std::move(registration));
	RebuildPlansLocked_();
	return handle;
}

void QueryEngine::Unregister(const QueryHandle handle)
{
	const std::lock_guard lock(mutex_);
	registrations_.erase(handle.value);
	RebuildPlansLocked_();
}

void QueryEngine::RebuildPlansLocked_()
{
	// Per stream: raw retention is the largest offset + length over its window elements; each EMA element
	// contributes one (tau, offset) config, shared when identical. EMA lengths do not extend retention.
	plans_.clear();
	// The chain router only needs to record while some registration reads a frame stream, so count those.
	std::size_t frameConsumers = 0;
	for (const auto& entry : registrations_) {
		const Registration_& registration = entry.second;
		frameConsumers += registration.frameParticipation ? 1 : 0;
		for (const RegisteredElement_& element : registration.elements) {
			StreamPlan_& plan = plans_[element.element.streamId.value];
			if (const auto* ema = std::get_if<EmaStat>(&element.element.stat)) {
				const EmaConfig_ config{.tauNs = ema->tauNs, .offsetNs = element.window.offsetNs};
				if (std::ranges::find(plan.emaConfigs, config) == plan.emaConfigs.end()) {
					plan.emaConfigs.push_back(config);
				}
			} else {
				plan.rawRetentionNs = std::max(plan.rawRetentionNs, element.window.offsetNs + element.window.lengthNs);
			}
		}
	}

	// Chain routing follows the frame-participation consumers. Setting the count here keeps the router in step with
	// Register and Unregister.
	router_.SetQueryConsumers(frameConsumers);

	// Reconcile existing series with the new plans: streams nobody reads lose their series entirely; the rest
	// keep their history and EMA states, adjusted to the new plan.
	for (auto it = series_.begin(); it != series_.end();) {
		const auto planIt = plans_.find(it->first.streamValue);
		if (planIt == plans_.end()) {
			it = series_.erase(it);
			continue;
		}
		Series_& series = *it->second;
		const std::lock_guard seriesLock(series.mutex);
		SyncEmaStatesLocked_(series, planIt->second);
		PruneSamplesLocked_(series, planIt->second.rawRetentionNs);
		++it;
	}
}

void QueryEngine::SyncEmaStatesLocked_(Series_& series, const StreamPlan_& plan)
{
	// Drop states whose config no element uses any more.
	std::erase_if(series.emaStates, [&plan](const EmaState_& state) {
		return std::ranges::find(plan.emaConfigs, state.config) == plan.emaConfigs.end();
	});
	// Add states for configs not yet present; a new state starts at the next sample it receives.
	for (const EmaConfig_& config : plan.emaConfigs) {
		const bool exists =
			std::ranges::any_of(series.emaStates, [&config](const EmaState_& state) { return state.config == config; });
		if (!exists) {
			EmaState_ state{};
			state.config = config;
			series.emaStates.push_back(std::move(state));
		}
	}
}

QueryEngine::Series_& QueryEngine::SeriesFor_(const msr::StreamId streamId, const std::uint64_t chain)
{
	const SeriesKey_ key{.streamValue = streamId.value, .chain = chain};
	if (auto it = series_.find(key); it != series_.end()) {
		return *it->second;
	}
	auto series = std::make_unique<Series_>();
	series->streamId = streamId;
	series->chain = chain;
	series->binding = bindings_.at(streamId.value);
	// The series is not visible to pollers yet, so only mutex_ (held by the caller) guards this setup.
	SyncEmaStatesLocked_(*series, plans_.at(streamId.value));
	Series_& ref = *series;
	series_.emplace(key, std::move(series));
	return ref;
}

void QueryEngine::PruneSamplesLocked_(Series_& series, const std::int64_t retentionNs)
{
	// Zero retention (stream read only by EMA elements) keeps no raw history.
	if (retentionNs <= 0) {
		series.samples.clear();
		return;
	}
	if (series.samples.empty()) {
		return;
	}
	// Samples are time ordered, so the expired ones form a prefix; retention counts back from the newest sample.
	const std::int64_t oldest = (std::int64_t)series.samples.back().timestampNs.value - retentionNs;
	auto eraseTo = series.samples.begin();
	while (eraseTo != series.samples.end() && (std::int64_t)eraseTo->timestampNs.value < oldest) {
		++eraseTo;
	}
	series.samples.erase(series.samples.begin(), eraseTo);
	if (series.samples.size() > kMaxSamplesPerSeries) {
		series.samples.erase(series.samples.begin(), series.samples.end() - (std::ptrdiff_t)kMaxSamplesPerSeries);
	}
}

void QueryEngine::OnEvent(const msr::StreamEvent& event)
{
	std::vector<EmaDiscard_> discards;
	{
		const std::lock_guard lock(mutex_);
		IngestLocked_(event, discards);
	}

	// Logged after mutex_ is released.
	for (const EmaDiscard_& discard : discards) {
		spdlog::debug("query engine: discarded out-of-order EMA sample stream={} chain={} sampleNs={} "
					  "lastFoldedNs={} tauNs={} offsetNs={} discarded={}",
					  discard.streamId.value, discard.chain, discard.sampleNs, discard.lastFoldedNs, discard.tauNs,
					  discard.offsetNs, discard.discardedCount);
	}
}

void QueryEngine::IngestLocked_(const msr::StreamEvent& event, std::vector<EmaDiscard_>& discards)
{
	const auto bindingIt = bindings_.find(event.streamId.value);
	if (bindingIt == bindings_.end()) {
		return;
	}
	const msr::StreamAggregationBinding& binding = bindingIt->second;

	if (swapchainStream_ && event.streamId == *swapchainStream_) {
		// The router ignores handles while it has no consumer, so no gate is needed here.
		std::uint64_t chain = 0;
		if (const auto* v = std::get_if<std::uint64_t>(&event.value)) {
			chain = *v;
		} else if (const auto* v = std::get_if<std::uint32_t>(&event.value)) {
			chain = *v;
		}
		router_.OnSwapchainHandle(event.groupId, chain, event.timestampNs);
		return;
	}

	// Streams that no registered element reads are not stored at all.
	const auto planIt = plans_.find(event.streamId.value);
	if (planIt == plans_.end()) {
		return;
	}
	const StreamPlan_& plan = planIt->second;

	std::uint64_t chain = 0;
	if (binding.participation == msr::StreamAggregationParticipation::Frame) {
		chain = router_.ChainForGroup(event.groupId);
		if (chain == 0) {
			return;
		}
	}
	const Sample_ sample{.timestampNs = event.timestampNs, .bits = BitsFromPayload_(event.value, binding.valueKind)};
	Series_& series = SeriesFor_(event.streamId, chain);
	const std::lock_guard seriesLock(series.mutex);

	// Raw history for window statistics, pruned to this stream's own retention.
	if (plan.rawRetentionNs > 0) {
		series.samples.push_back(sample);
		PruneSamplesLocked_(series, plan.rawRetentionNs);
	}

	// EMA: a sample older than the newest folded one cannot join the recurrence, so it is discarded.
	// Otherwise it is inserted in timestamp order and every pending sample at or before newest - offset is
	// folded now. Polls only read the folded value. The newest pending sample is the newest sample seen:
	// it is never folded when offset > 0, and with offset 0 nothing newer than lastFoldedNs can arrive.
	const double value = AsDouble_(sample.bits, binding.valueKind);
	for (EmaState_& state : series.emaStates) {
		if (state.started && sample.timestampNs.value < state.lastFoldedNs) {
			++state.discardedCount;
			if (state.discardedCount == 1 || state.discardedCount % kEmaDiscardLogPeriod == 0) {
				discards.push_back(EmaDiscard_{.streamId = event.streamId,
											   .chain = chain,
											   .sampleNs = sample.timestampNs.value,
											   .lastFoldedNs = state.lastFoldedNs,
											   .tauNs = state.config.tauNs,
											   .offsetNs = state.config.offsetNs,
											   .discardedCount = state.discardedCount});
			}
			continue;
		}

		const auto insertIt =
			std::ranges::upper_bound(state.pending, sample.timestampNs.value, {},
									 [](const EmaPending_& pending) { return pending.timestampNs.value; });
		state.pending.insert(insertIt, EmaPending_{.timestampNs = sample.timestampNs, .value = value});

		const std::int64_t boundary = (std::int64_t)state.pending.back().timestampNs.value - state.config.offsetNs;
		while (!state.pending.empty() && ((std::int64_t)state.pending.front().timestampNs.value <= boundary ||
										  state.pending.size() > kMaxSamplesPerSeries)) {
			const EmaPending_ folded = state.pending.front();
			state.pending.pop_front();
			if (!state.started) {
				state.started = true;
				state.ema = folded.value;
			} else {
				const double dt = (double)((std::int64_t)folded.timestampNs.value - (std::int64_t)state.lastFoldedNs);
				const double decay = std::exp(-dt / state.config.tauNs);
				state.ema = decay * state.ema + (1.0 - decay) * folded.value;
			}
			state.lastFoldedNs = folded.timestampNs.value;
		}
	}
}

std::uint64_t QueryEngine::ChainForGroup(const msr::GroupId groupId) const { return router_.ChainForGroup(groupId); }

std::uint64_t QueryEngine::ActiveChainAt(const msr::TimestampNs timestampNs)
{
	return router_.ActiveChainAt(timestampNs);
}

bool QueryEngine::ChainRoutingActive() const { return router_.Active(); }

void QueryEngine::RetainChainRouting() { router_.AcquireLease(); }

void QueryEngine::ReleaseChainRouting() { router_.ReleaseLease(); }

void QueryEngine::SetChainTransitionListener(ChainRouter::TransitionListener listener)
{
	router_.SetTransitionListener(std::move(listener));
}

void QueryEngine::Clear()
{
	const std::lock_guard lock(mutex_);
	series_.clear();
	router_.Clear();
	for (auto& entry : registrations_) {
		entry.second.sequence = 0;
	}
}

std::size_t QueryEngine::RetainedSampleCount(const msr::StreamId streamId) const
{
	const std::lock_guard lock(mutex_);
	std::size_t count = 0;
	for (const auto& entry : series_) {
		if (entry.first.streamValue == streamId.value) {
			const std::lock_guard seriesLock(entry.second->mutex);
			count += entry.second->samples.size();
		}
	}
	return count;
}

std::size_t QueryEngine::RetainedEmaPendingCount(const msr::StreamId streamId) const
{
	const std::lock_guard lock(mutex_);
	std::size_t count = 0;
	for (const auto& entry : series_) {
		if (entry.first.streamValue == streamId.value) {
			const std::lock_guard seriesLock(entry.second->mutex);
			for (const EmaState_& state : entry.second->emaStates) {
				count += state.pending.size();
			}
		}
	}
	return count;
}

std::uint64_t QueryEngine::EmaDiscardedSampleCount(const msr::StreamId streamId) const
{
	const std::lock_guard lock(mutex_);
	std::uint64_t count = 0;
	for (const auto& entry : series_) {
		if (entry.first.streamValue == streamId.value) {
			const std::lock_guard seriesLock(entry.second->mutex);
			for (const EmaState_& state : entry.second->emaStates) {
				count += state.discardedCount;
			}
		}
	}
	return count;
}

QueryItem QueryEngine::Evaluate_(const RegisteredElement_& element, const std::uint64_t selectedChain,
								 const msr::TimestampNs nowNs) const
{
	const auto bindingIt = bindings_.find(element.element.streamId.value);
	if (bindingIt == bindings_.end()) {
		return QueryItem{.status = ItemStatus::Unavailable};
	}
	const msr::StreamAggregationBinding& binding = bindingIt->second;
	std::uint64_t chain = 0;
	if (binding.participation == msr::StreamAggregationParticipation::Frame) {
		if (selectedChain == 0) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		chain = selectedChain;
	}
	const SeriesKey_ key{.streamValue = element.element.streamId.value, .chain = chain};
	const auto seriesIt = series_.find(key);
	if (seriesIt == series_.end()) {
		return QueryItem{.status = ItemStatus::NoData};
	}
	Series_& series = *seriesIt->second;
	const std::lock_guard lock(series.mutex);

	const std::int64_t windowEnd = (std::int64_t)nowNs.value - element.window.offsetNs;
	const std::int64_t windowStart = windowEnd - element.window.lengthNs;
	const StatSpec& stat = element.element.stat;
	const StatWeighting weighting = WeightingOf_(stat);

	// EMA reads the value folded on arrival; the poll time and window length do not apply.
	if (const auto* emaStat = std::get_if<EmaStat>(&stat)) {
		const EmaConfig_ wanted{.tauNs = emaStat->tauNs, .offsetNs = element.window.offsetNs};
		const auto stateIt = std::ranges::find_if(series.emaStates,
												  [&wanted](const EmaState_& state) { return state.config == wanted; });
		if (stateIt == series.emaStates.end() || !stateIt->started) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		return QueryItem{.status = ItemStatus::Ok, .value = stateIt->ema};
	}

	// Binary search for the first sample at or after windowStart.
	const auto beginIt = std::ranges::lower_bound(series.samples, (std::uint64_t)std::max<std::int64_t>(0, windowStart),
												  {}, [](const Sample_& s) { return s.timestampNs.value; });
	const auto endIt = std::ranges::lower_bound(series.samples, (std::uint64_t)std::max<std::int64_t>(0, windowEnd), {},
												[](const Sample_& s) { return s.timestampNs.value; });

	const bool partial =
		!series.samples.empty() && (std::int64_t)series.samples.front().timestampNs.value > windowStart;
	std::vector<Sample_> slice(beginIt, endIt);

	// TimeHeld: cover the left edge with the last sample before the window.
	Sample_ held{};
	bool hasHeld = false;
	if (weighting == StatWeighting::TimeHeld) {
		if (beginIt != series.samples.begin()) {
			held = *std::prev(beginIt);
			hasHeld = true;
		}
	}

	if (std::holds_alternative<CountStat>(stat)) {
		return QueryItem{.status = ItemStatus::Ok, .value = (std::uint64_t)slice.size()};
	}
	if (std::holds_alternative<NewestStat>(stat)) {
		if (slice.empty()) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		return QueryItem{.status = ItemStatus::Ok, .value = ValueFromBits_(slice.back().bits, binding.valueKind)};
	}
	if (std::holds_alternative<OldestStat>(stat)) {
		if (slice.empty()) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		return QueryItem{.status = ItemStatus::Ok, .value = ValueFromBits_(slice.front().bits, binding.valueKind)};
	}

	if (slice.empty() && !(weighting == StatWeighting::TimeHeld && hasHeld)) {
		return QueryItem{.status = ItemStatus::NoData};
	}

	if (std::holds_alternative<MinStat>(stat) || std::holds_alternative<MaxStat>(stat)) {
		if (slice.empty()) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		const bool isMin = std::holds_alternative<MinStat>(stat);
		Sample_ best = slice.front();
		for (const Sample_& sample : slice) {
			const double a = AsDouble_(sample.bits, binding.valueKind);
			const double b = AsDouble_(best.bits, binding.valueKind);
			if ((isMin && a < b) || (!isMin && a > b)) {
				best = sample;
			}
		}
		return QueryItem{.status = partial ? ItemStatus::Partial : ItemStatus::Ok,
						 .value = ValueFromBits_(best.bits, binding.valueKind)};
	}

	if (std::holds_alternative<AnyStat>(stat) || std::holds_alternative<AllStat>(stat)) {
		if (slice.empty()) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		bool any = false;
		bool all = true;
		for (const Sample_& sample : slice) {
			const bool bit = sample.bits != 0;
			any = any || bit;
			all = all && bit;
		}
		return QueryItem{.status = partial ? ItemStatus::Partial : ItemStatus::Ok,
						 .value = std::holds_alternative<AnyStat>(stat) ? any : all};
	}

	if (std::holds_alternative<ModeStat>(stat)) {
		std::unordered_map<std::uint64_t, double> weights;
		if (weighting == StatWeighting::TimeHeld) {
			std::vector<Sample_> heldSlice;
			if (hasHeld) {
				heldSlice.push_back(held);
			}
			heldSlice.insert(heldSlice.end(), slice.begin(), slice.end());
			if (heldSlice.empty()) {
				return QueryItem{.status = ItemStatus::NoData};
			}
			for (std::size_t i = 0; i < heldSlice.size(); ++i) {
				const std::int64_t start =
					i == 0 && hasHeld ? windowStart : (std::int64_t)heldSlice[i].timestampNs.value;
				const std::int64_t end =
					i + 1 < heldSlice.size() ? (std::int64_t)heldSlice[i + 1].timestampNs.value : windowEnd;
				const double heldNs = (double)std::max<std::int64_t>(0, end - start);
				weights[heldSlice[i].bits] += heldNs;
			}
		} else {
			for (const Sample_& sample : slice) {
				weights[sample.bits] += 1.0;
			}
		}
		std::uint64_t bestBits = 0;
		double bestWeight = -1.0;
		for (const auto& [bits, weight] : weights) {
			if (weight > bestWeight || (weight == bestWeight && bits < bestBits)) {
				bestBits = bits;
				bestWeight = weight;
			}
		}
		return QueryItem{.status = partial ? ItemStatus::Partial : ItemStatus::Ok,
						 .value = ValueFromBits_(bestBits, binding.valueKind)};
	}

	// Mean / Percentile / ReciprocalMean (numeric).
	std::vector<double> values;
	// (value, held nanoseconds) per sample; filled only for TimeHeld, where a percentile is weighted by time.
	std::vector<std::pair<double, double>> valueWeights;
	double sum = 0.0;
	double weightSum = 0.0;
	if (weighting == StatWeighting::TimeHeld) {
		std::vector<Sample_> heldSlice;
		if (hasHeld) {
			heldSlice.push_back(held);
		}
		heldSlice.insert(heldSlice.end(), slice.begin(), slice.end());
		if (heldSlice.empty()) {
			return QueryItem{.status = ItemStatus::NoData};
		}
		for (std::size_t i = 0; i < heldSlice.size(); ++i) {
			const std::int64_t start = (i == 0 && hasHeld) ? windowStart : (std::int64_t)heldSlice[i].timestampNs.value;
			const std::int64_t end =
				i + 1 < heldSlice.size() ? (std::int64_t)heldSlice[i + 1].timestampNs.value : windowEnd;
			const double heldNs = (double)std::max<std::int64_t>(0, end - start);
			if (heldNs <= 0.0) {
				continue;
			}
			const double value = AsDouble_(heldSlice[i].bits, binding.valueKind);
			sum += value * heldNs;
			weightSum += heldNs;
			values.push_back(value);
			valueWeights.emplace_back(value, heldNs);
		}
		if (weightSum <= 0.0) {
			return QueryItem{.status = ItemStatus::NoData};
		}
	} else {
		values.reserve(slice.size());
		for (const Sample_& sample : slice) {
			const double value = AsDouble_(sample.bits, binding.valueKind);
			values.push_back(value);
			sum += value;
		}
		weightSum = (double)values.size();
	}

	if (values.empty()) {
		return QueryItem{.status = ItemStatus::NoData};
	}

	const ItemStatus status = partial ? ItemStatus::Partial : ItemStatus::Ok;
	if (std::holds_alternative<MeanStat>(stat)) {
		return QueryItem{.status = status, .value = sum / weightSum};
	}
	if (const auto* reciprocal = std::get_if<ReciprocalMeanStat>(&stat)) {
		const double mean = sum / weightSum;
		if (mean == 0.0) {
			return QueryItem{.status = ItemStatus::Unavailable};
		}
		return QueryItem{.status = status, .value = reciprocal->scale / mean};
	}
	if (const auto* percentile = std::get_if<PercentileStat>(&stat)) {
		if (weighting == StatWeighting::TimeHeld) {
			// Time-weighted: the smallest value whose held time reaches the fraction of the total held time.
			std::ranges::sort(valueWeights, {}, &std::pair<double, double>::first);
			const double target = percentile->fraction * weightSum;
			double cumulative = 0.0;
			double value = valueWeights.back().first;
			for (const auto& [sampleValue, heldNs] : valueWeights) {
				cumulative += heldNs;
				if (cumulative >= target) {
					value = sampleValue;
					break;
				}
			}
			return QueryItem{.status = status, .value = value};
		}
		std::ranges::sort(values);
		const double rank = percentile->fraction * (double)(values.size() - 1);
		const std::size_t low = (std::size_t)rank;
		const std::size_t high = std::min(low + 1, values.size() - 1);
		const double weight = rank - (double)low;
		const double value = values[low] * (1.0 - weight) + values[high] * weight;
		return QueryItem{.status = status, .value = value};
	}
	return QueryItem{.status = ItemStatus::Unavailable};
}

QueryResult QueryEngine::Poll(const QueryHandle handle, const msr::TimestampNs nowNs)
{
	const std::lock_guard lock(mutex_);
	const auto it = registrations_.find(handle.value);
	if (it == registrations_.end()) {
		return {};
	}
	Registration_& registration = it->second;
	++registration.sequence;

	// Only sets with frame-participation elements read a chain; the router decides it once for everyone at nowNs.
	const std::uint64_t selected = registration.frameParticipation ? router_.ActiveChainAt(nowNs) : 0;

	QueryResult result{};
	result.sequence = registration.sequence;
	result.pollTimeNs = (std::int64_t)nowNs.value;
	result.selectedSwapchain = selected;
	result.items.reserve(registration.elements.size());
	for (const RegisteredElement_& element : registration.elements) {
		result.items.push_back(Evaluate_(element, selected, nowNs));
	}
	return result;
}
} // namespace pmon::lin::agg
