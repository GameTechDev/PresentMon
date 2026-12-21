// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <OverlayRecorder.h>

#include "OverlayChannelHandler.h"

#include <Aggregation/QueryEngine.h>
#include <CommonUtilities/MonotonicClock.h>

#include <spdlog/spdlog.h>

#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace pmon::lin::ovl {
namespace {
/// Catalog ids the recorder consumes.
constexpr std::array<const char*, 6> kRequired{
	"#gpu_util_percent", "#gpu_temp_celsius",	  "#cpu_util_percent",
	"#cpu_temp_celsius", "#presented_frame_time", "#swapchain_handle",
};
/// Catalog id of the frame-time stream (polled series and the raw graph series).
constexpr const char* kFrameTimeStream = "#presented_frame_time";
/// Catalog id of the swap chain handle stream.
constexpr const char* kSwapchainStream = "#swapchain_handle";

/// One series the panel consumes, authored here.
struct SeriesDef_
{
	/// Wire id.
	uint16_t id;
	/// Token widgets bind to.
	const char* token;
	/// Catalog id of the source stream.
	const char* stream;
	/// Statistic of a polled series (unused for the raw series).
	agg::StatSpec stat;
	/// SeriesRole.
	SeriesRole role;
	/// True when the series is polled; false when each raw event is forwarded.
	bool polled;
};

constexpr agg::StatSpec kMeanPerSample_{agg::MeanStat{.weighting = agg::StatWeighting::PerSample}};
constexpr agg::StatSpec kMeanHeld_{agg::MeanStat{.weighting = agg::StatWeighting::TimeHeld}};
constexpr agg::StatSpec kFps_{agg::ReciprocalMeanStat{.scale = 1000.0}};

/// Fixed panel series; the polled ones come first (series id == index).
constexpr std::array<SeriesDef_, 8> kSeries{{
	{0, "frame_time", kFrameTimeStream, kMeanPerSample_, SeriesRole::Readout, true},
	{1, "fps", kFrameTimeStream, kFps_, SeriesRole::Readout, true},
	{2, "gpu_util", "#gpu_util_percent", kMeanHeld_, SeriesRole::Readout, true},
	{3, "gpu_temp", "#gpu_temp_celsius", kMeanHeld_, SeriesRole::Readout, true},
	{4, "cpu_util", "#cpu_util_percent", kMeanHeld_, SeriesRole::Readout, true},
	{5, "cpu_temp", "#cpu_temp_celsius", kMeanHeld_, SeriesRole::Readout, true},
	{6, "frame_time_avg", kFrameTimeStream, kMeanPerSample_, SeriesRole::Graph, true},
	{7, "frame_time_raw", kFrameTimeStream, {}, SeriesRole::Graph, false},
}};
/// Number of polled series (a prefix of kSeries).
constexpr std::size_t kPolledCount = 7;
/// Polled series on the shared query, sent in one record every pollPeriod (ids 0 through 5).
constexpr std::size_t kSharedCount = 6;
/// Series id of the average frame-time graph; it has its own query, polled every graphPollPeriod.
constexpr std::size_t kFrameTimeAverageSeriesId = 6;
/// Series id of the raw frame-time graph.
constexpr uint16_t kRawSeriesId = 7;
static_assert(kSeries.size() <= kMaxSeries);
static_assert(kSharedCount == kFrameTimeAverageSeriesId);

/// Schema of kSeries: the average graph carries `graphPeriodNs`, the other polled series `pollPeriodNs`.
SeriesSchema MakeSchema_(const uint64_t pollPeriodNs, const uint64_t graphPeriodNs)
{
	SeriesSchema schema;
	for (const SeriesDef_& def : kSeries) {
		const uint64_t periodNs = (std::size_t)def.id == kFrameTimeAverageSeriesId ? graphPeriodNs : pollPeriodNs;
		schema.series.Push(SeriesDescriptor{
			.seriesId = def.id,
			.token = ipc::BoundedString<kSeriesTokenBytes>(std::string(def.token)),
			.kind = (uint8_t)SeriesTag::Double,
			.role = (uint8_t)def.role,
			.periodNs = def.polled ? periodNs : 0,
			.enumId = 0,
		});
	}
	return schema;
}

/// Registers `elements` over `window`. An invalid combination is retried without time-held weighting; empty when
/// the retry is refused too.
std::optional<agg::QueryHandle> RegisterWithFallback_(agg::QueryEngine& engine, std::vector<agg::QueryElement> elements,
													  const agg::WindowSpec window)
{
	try {
		return engine.Register(elements, window);
	} catch (const std::invalid_argument& error) {
		spdlog::warn("overlay recorder: series registration failed ({}); retrying without time-held weighting",
					 error.what());
	}
	for (agg::QueryElement& element : elements) {
		if (auto* mean = std::get_if<agg::MeanStat>(&element.stat)) {
			mean->weighting = agg::StatWeighting::PerSample;
		}
	}
	try {
		return engine.Register(elements, window);
	} catch (const std::invalid_argument& retryError) {
		spdlog::error("overlay recorder: series registration failed: {}", retryError.what());
		return std::nullopt;
	}
}

/// Wire point for `item` of series `seriesId`. Ok and Partial carry a value (Partial means the window started
/// before the oldest retained sample, but the statistic is still computed); NoData and Unavailable are Missing.
SeriesPoint ToPoint_(const uint16_t seriesId, const int64_t timestampNs, const agg::QueryItem& item)
{
	SeriesPoint point{.seriesId = seriesId, .timestampNs = timestampNs};
	if (item.status != agg::ItemStatus::Ok && item.status != agg::ItemStatus::Partial) {
		return point;
	}
	if (const double* value = std::get_if<double>(&item.value)) {
		point.tag = (uint8_t)SeriesTag::Double;
		point.payload = std::bit_cast<std::uint64_t>(*value);
	} else if (const std::int64_t* value = std::get_if<std::int64_t>(&item.value)) {
		point.tag = (uint8_t)SeriesTag::Int64;
		point.payload = (uint64_t)*value;
	} else if (const std::uint64_t* value = std::get_if<std::uint64_t>(&item.value)) {
		point.tag = (uint8_t)SeriesTag::UInt64;
		point.payload = *value;
	} else if (const bool* value = std::get_if<bool>(&item.value)) {
		point.tag = (uint8_t)SeriesTag::Bool;
		point.payload = *value ? 1 : 0;
	} else if (const agg::EnumKey* value = std::get_if<agg::EnumKey>(&item.value)) {
		point.tag = (uint8_t)SeriesTag::Enum;
		point.payload = (uint64_t)(int64_t)*value;
	}
	return point;
}

/** Posts series records to the target and keeps the target's replica consistent: full state (control, schema,
 * clear all) goes out when a target connects, and after any refused post further points are dropped until a full
 * state resync succeeds. Thread-safe (poll thread, event delivery threads, and the reactor thread call it). */
class SeriesPublisher_
{
public:
	/// Publishes through `handler` with the fixed `schema`.
	SeriesPublisher_(OverlayChannelHandler& handler, SeriesSchema schema)
		: handler_(handler)
		, schema_(std::move(schema))
	{}

	/// Posts `points` to the target (dropped while a resync is pending and failing).
	void Publish(const SeriesPoints& points)
	{
		if (points.points.Empty()) {
			return;
		}
		const std::lock_guard lock(mutex_);
		if (resync_ && !ResyncLocked_()) {
			return;
		}
		if (!handler_.PostSeriesPoints(points)) {
			resync_ = true;
		}
	}

	/// Clears `seriesId` on the target (a pending resync clears everything anyway).
	void Clear(const uint16_t seriesId)
	{
		const std::lock_guard lock(mutex_);
		if (resync_) {
			return;
		}
		if (!handler_.PostSeriesClear(SeriesClear{.seriesId = seriesId})) {
			resync_ = true;
		}
	}

	/// Sends the full state to one target connection (connect or newly isPresenter).
	void FullState(const uint64_t connectionId)
	{
		const std::lock_guard lock(mutex_);
		if (!FullStateLocked_(connectionId)) {
			resync_ = true;
		}
	}
private:
	/// Control, schema, clear-all to `connectionId`; caller holds `mutex_`.
	bool FullStateLocked_(const uint64_t connectionId)
	{
		return handler_.PostControlTo(connectionId) && handler_.PostSchemaTo(connectionId, schema_) &&
			   handler_.PostClearTo(connectionId, SeriesClear{.seriesId = kSeriesClearAll});
	}

	/// Full state to every target connection; clears the resync flag on success. Caller holds `mutex_`.
	bool ResyncLocked_()
	{
		for (const uint64_t connectionId : handler_.PresenterConnections()) {
			if (!FullStateLocked_(connectionId)) {
				return false;
			}
		}
		resync_ = false;
		handler_.NoteResync();
		return true;
	}

	/// Send path.
	OverlayChannelHandler& handler_;
	/// Schema every full state carries.
	const SeriesSchema schema_;
	/// Guards `resync_` and orders posts.
	std::mutex mutex_;
	/// A post failed; the target's replica is unknown until a full state resync succeeds.
	bool resync_ = false;
};
} // namespace

struct OverlayRecorder::Impl_
{
	/// Event sink: feeds the engine, then forwards raw frame-time events of the active swap chain.
	class RawForwarder_ final : public msr::IEventSink
	{
	public:
		/// Forwards for `owner`.
		explicit RawForwarder_(Impl_& owner)
			: owner_(owner)
		{}
		void OnEvent(const msr::StreamEvent& event) override { owner_.OnEvent(event); }
	private:
		/// Recorder state.
		Impl_& owner_;
	};

	explicit Impl_(ipc::RecorderReactor& reactor, OverlayRecorderConfig configIn)
		: config(configIn)
		, handler(reactor)
		, publisher(handler, MakeSchema_((uint64_t)std::chrono::nanoseconds(configIn.pollPeriod).count(),
										 (uint64_t)std::chrono::nanoseconds(configIn.graphPollPeriod).count()))
		, forwarder(*this)
	{
		handler.SetFullStateCallback([this](const uint64_t connectionId) { publisher.FullState(connectionId); });
		// Every change of the routed chain (including to or from none) restarts the raw graph, since its points
		// belonged to the previous chain.
		engine.SetChainTransitionListener([this](msr::TimestampNs, std::uint64_t) { publisher.Clear(kRawSeriesId); });
	}

	/// Engine ingestion plus raw forwarding.
	void OnEvent(const msr::StreamEvent& event)
	{
		engine.OnEvent(event);
		const uint32_t raw = rawStream.load(std::memory_order_acquire);
		if (raw == 0 || event.streamId.value != raw - 1) {
			return;
		}
		// Forward only when the event's group belongs to the chain the router had in force at the event time.
		// The router decides the chain, so this path does no selection of its own.
		const std::uint64_t chain = engine.ChainForGroup(event.groupId);
		const std::uint64_t active = engine.ActiveChainAt(event.timestampNs);
		if (active == 0 || chain != active) {
			return;
		}
		const std::optional<double> value = msr::StreamPayloadAsDouble(event.value);
		if (!value) {
			return;
		}
		SeriesPoints points;
		points.points.Push(SeriesPoint{.seriesId = kRawSeriesId,
									   .timestampNs = (int64_t)event.timestampNs.value + config.frameTimeRawOffsetNs,
									   .tag = (uint8_t)SeriesTag::Double,
									   .payload = std::bit_cast<std::uint64_t>(*value)});
		publisher.Publish(points);
	}

	/// Polls the shared query and publishes one SeriesPoints record holding the readout and telemetry series.
	void PollReadouts()
	{
		agg::QueryHandle handle;
		std::vector<std::size_t> itemSeries;
		bool graphLive = false;
		{
			const std::lock_guard lock(mutex);
			handle = queryHandle;
			itemSeries = slots;
			graphLive = graphHandle.value != 0;
		}
		if (handle.value == 0) {
			return;
		}
		const std::int64_t nowNs = (std::int64_t)util::MonotonicNowNs();
		const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{(std::uint64_t)nowNs});
		SeriesPoints points;
		std::array<bool, kSharedCount> covered{};
		for (std::size_t i = 0; i < itemSeries.size() && i < result.items.size(); ++i) {
			points.points.Push(ToPoint_((uint16_t)itemSeries[i], nowNs, result.items[i]));
			covered[itemSeries[i]] = true;
		}
		// Series without a resolved stream still publish (Missing) so the panel shows NA rather than stale data.
		for (std::size_t i = 0; i < kSharedCount; ++i) {
			if (!covered[i]) {
				points.points.Push(SeriesPoint{.seriesId = (uint16_t)i, .timestampNs = nowNs});
			}
		}
		if (!graphLive) {
			points.points.Push(SeriesPoint{.seriesId = (uint16_t)kFrameTimeAverageSeriesId, .timestampNs = nowNs});
		}
		publisher.Publish(points);
	}

	/// Polls the average frame-time graph query and publishes its one point, stamped at the poll time.
	void PollGraph()
	{
		agg::QueryHandle handle;
		{
			const std::lock_guard lock(mutex);
			handle = graphHandle;
		}
		if (handle.value == 0) {
			return;
		}
		const std::int64_t nowNs = (std::int64_t)util::MonotonicNowNs();
		const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{(std::uint64_t)nowNs});
		if (result.items.empty()) {
			return;
		}
		SeriesPoints points;
		points.points.Push(ToPoint_((uint16_t)kFrameTimeAverageSeriesId, nowNs, result.items.front()));
		publisher.Publish(points);
	}

	/// One poll of both lanes now.
	void PollAll()
	{
		PollGraph();
		PollReadouts();
	}

	/// Poll thread body: the graph lane every graphPollPeriod, the readout lane every pollPeriod.
	void Run()
	{
		const std::int64_t readoutPeriodNs = (std::int64_t)std::chrono::nanoseconds(config.pollPeriod).count();
		std::int64_t nextReadoutNs = (std::int64_t)util::MonotonicNowNs() + readoutPeriodNs;
		std::unique_lock lock(mutex);
		while (!stopping) {
			if (wake.wait_for(lock, config.graphPollPeriod, [this] { return stopping; })) {
				break;
			}
			lock.unlock();
			PollGraph();
			const std::int64_t nowNs = (std::int64_t)util::MonotonicNowNs();
			if (nowNs >= nextReadoutNs) {
				PollReadouts();
				nextReadoutNs += readoutPeriodNs;
				if (nextReadoutNs <= nowNs) {
					nextReadoutNs = nowNs + readoutPeriodNs;
				}
			}
			lock.lock();
		}
	}

	/// Tunables.
	OverlayRecorderConfig config;
	/// Channel handler.
	OverlayChannelHandler handler;
	/// Series publisher over `handler`.
	SeriesPublisher_ publisher;
	/// Aggregation engine fed by the sink.
	agg::QueryEngine engine;
	/// Public sink.
	RawForwarder_ forwarder;
	/// Stream id value plus one of the raw frame-time stream; 0 before ResolveStreams.
	std::atomic<uint32_t> rawStream{0};
	/// True while ResolveStreams holds a chain-router lease for the raw stream. Touched only by ResolveStreams and the
	/// destructor, which never run concurrently.
	bool rawLease = false;
	/// Guards `queryHandle`, `graphHandle`, `slots`, `stopping`, and `presenterPid`.
	std::mutex mutex;
	/// Wakes the poll thread on shutdown.
	std::condition_variable wake;
	/// Registered shared query (readouts and telemetry); value 0 before ResolveStreams.
	agg::QueryHandle queryHandle{};
	/// Registered average frame-time graph query; value 0 before ResolveStreams or when its stream is unresolved.
	agg::QueryHandle graphHandle{};
	/// Series id (index into kSeries) of each element of `queryHandle`.
	std::vector<std::size_t> slots;
	/// Set by the destructor.
	bool stopping = false;
	/// Current target pid.
	std::uint32_t presenterPid = 0;
	/// Poll thread (declared last; joined in the destructor).
	std::thread thread;
};

OverlayRecorder::OverlayRecorder(ipc::RecorderReactor& reactor, OverlayRecorderConfig config)
	: impl_(std::make_unique<Impl_>(reactor, config))
{
	impl_->thread = std::thread([impl = impl_.get()] { impl->Run(); });
}

OverlayRecorder::~OverlayRecorder()
{
	{
		const std::lock_guard lock(impl_->mutex);
		impl_->stopping = true;
	}
	impl_->wake.notify_all();
	if (impl_->thread.joinable()) {
		impl_->thread.join();
	}
	// The poll thread is gone, so the lease can be released without racing ResolveStreams.
	if (impl_->rawLease) {
		impl_->engine.ReleaseChainRouting();
		impl_->rawLease = false;
	}
}

std::vector<std::string> OverlayRecorder::RequiredStreams() const
{
	return std::vector<std::string>(kRequired.begin(), kRequired.end());
}

msr::IEventSink& OverlayRecorder::Sink() { return impl_->forwarder; }

void OverlayRecorder::ResolveStreams(const std::unordered_map<std::string, msr::StreamId>& catalogToStream,
									 const std::unordered_map<std::uint32_t, msr::StreamAggregationBinding>& bindings)
{
	for (const auto& entry : catalogToStream) {
		const auto binding = bindings.find(entry.second.value);
		if (binding != bindings.end()) {
			impl_->engine.DeclareStream(entry.second, binding->second);
		}
	}
	if (const auto swapchain = catalogToStream.find(kSwapchainStream); swapchain != catalogToStream.end()) {
		impl_->engine.SetSwapchainHandleStream(swapchain->second);
	}
	if (const auto frameTime = catalogToStream.find(kFrameTimeStream);
		frameTime != catalogToStream.end() && bindings.contains(frameTime->second.value)) {
		impl_->rawStream.store(frameTime->second.value + 1, std::memory_order_release);
	}
	// The raw forwarder reads the router even when no registered query needs it, so hold a lease while the raw stream
	// is resolved and move the lease when this runs again.
	const bool wantRawLease = impl_->rawStream.load(std::memory_order_acquire) != 0;
	if (wantRawLease != impl_->rawLease) {
		if (wantRawLease) {
			impl_->engine.RetainChainRouting();
		} else {
			impl_->engine.ReleaseChainRouting();
		}
		impl_->rawLease = wantRawLease;
	}
	std::vector<agg::QueryElement> elements;
	std::vector<std::size_t> slots;
	std::optional<agg::QueryElement> graphElement;
	for (std::size_t i = 0; i < kPolledCount; ++i) {
		const auto stream = catalogToStream.find(kSeries[i].stream);
		// Unresolved or undeclared streams are skipped; `slots` maps result items back to series.
		if (stream == catalogToStream.end() || !bindings.contains(stream->second.value)) {
			continue;
		}
		agg::QueryElement element{.streamId = stream->second, .stat = kSeries[i].stat};
		if (i == kFrameTimeAverageSeriesId) {
			graphElement = std::move(element);
			continue;
		}
		slots.push_back(i);
		elements.push_back(std::move(element));
	}
	// Both queries keep the shared default window, which bounds their statistics. The active swap chain comes from
	// the engine's chain router, so the two lanes agree on it without sharing a window.
	const agg::WindowSpec window{.offsetNs = impl_->config.windowOffsetNs, .lengthNs = impl_->config.windowLengthNs};
	std::optional<agg::QueryHandle> shared;
	if (!elements.empty()) {
		shared = RegisterWithFallback_(impl_->engine, std::move(elements), window);
	}
	std::optional<agg::QueryHandle> graph;
	if (graphElement) {
		// Average frame-time graph: the mean of [now - d - L, now - d), with the grace offset d as an element window.
		graphElement->window = agg::WindowSpec{.offsetNs = impl_->config.frameTimeAverageOffsetNs,
											   .lengthNs = impl_->config.frameTimeAverageWindowNs};
		graph = RegisterWithFallback_(impl_->engine, {*graphElement}, window);
	}
	const std::lock_guard lock(impl_->mutex);
	if (shared) {
		if (impl_->queryHandle.value != 0) {
			impl_->engine.Unregister(impl_->queryHandle);
		}
		impl_->queryHandle = *shared;
		impl_->slots = std::move(slots);
	}
	if (graph) {
		if (impl_->graphHandle.value != 0) {
			impl_->engine.Unregister(impl_->graphHandle);
		}
		impl_->graphHandle = *graph;
	}
}

void OverlayRecorder::SetPresenterPid(const std::uint32_t pid)
{
	bool changed = false;
	{
		const std::lock_guard lock(impl_->mutex);
		changed = impl_->presenterPid != pid;
		impl_->presenterPid = pid;
	}
	if (changed) {
		// Clears the router too; its next chain change clears the raw series.
		impl_->engine.Clear();
	}
	impl_->handler.SetPresenterPid(pid);
}

void OverlayRecorder::PollNow() { impl_->PollAll(); }

void OverlayRecorder::SetVisible(const bool visible) { impl_->handler.SetVisible(visible); }

std::vector<std::uint32_t> OverlayRecorder::GetConnectedPids() const { return impl_->handler.GetConnectedPids(); }

OverlayChannelStats OverlayRecorder::Stats() const { return impl_->handler.Stats(); }

ipc::IChannelHandler& OverlayRecorder::ChannelHandler() { return impl_->handler; }
} // namespace pmon::lin::ovl
