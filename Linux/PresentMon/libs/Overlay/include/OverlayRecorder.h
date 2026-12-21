// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayRecorderTypes.h>

#include <Ipc/RecorderReactor.h>
#include <Measurement/IEventSink.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmon::lin::ovl {
/// Length L of the average frame-time graph window (nanoseconds).
inline constexpr std::int64_t kFrameTimeAverageWindowNs = 150'000'000;
/// Grace offset d of the average frame-time graph window (nanoseconds); the window ends d before the poll time.
inline constexpr std::int64_t kFrameTimeAverageOffsetNs = 50'000'000;

/// Tunables of the overlay recorder.
struct OverlayRecorderConfig
{
	/// Series poll period P for the readouts and telemetry.
	std::chrono::milliseconds pollPeriod{100};
	/// Poll period of the average frame-time graph line.
	std::chrono::milliseconds graphPollPeriod{10};
	/// Query window offset F from now to the window's right edge (nanoseconds).
	std::int64_t windowOffsetNs = 100'000'000;
	/// Query window length L (nanoseconds).
	std::int64_t windowLengthNs = 500'000'000;
	/// Grace offset d of the average frame-time graph window (nanoseconds). The window is [now - d - L, now - d).
	std::int64_t frameTimeAverageOffsetNs = kFrameTimeAverageOffsetNs;
	/// Length L of the average frame-time graph window (nanoseconds).
	std::int64_t frameTimeAverageWindowNs = kFrameTimeAverageWindowNs;
	/// Offset added to each raw frame-time sample's time on the graph (nanoseconds). Equal to the grace offset d: a
	/// frame's raw spike sits on the rising edge of the average box it causes, since the box first includes the frame
	/// at its event time plus d.
	std::int64_t frameTimeRawOffsetNs = kFrameTimeAverageOffsetNs;
};

/** Overlay facade for the session: owns the Overlay channel handler and publishes the panel's series to the target.
 * Polled series (frame time, FPS, gauges) come from a QueryEngine query polled every pollPeriod; the average frame-time
 * graph comes from its own query polled every graphPollPeriod. The raw frame-time graph series forwards each event of
 * the active swap chain. Full series state (control, schema, clear) is sent when the presenter connects and after any
 * refused post. Thread-safe. */
class OverlayRecorder
{
public:
	/// Creates the handler on `reactor` (the caller registers ChannelHandler() with it) and starts the poll thread.
	explicit OverlayRecorder(ipc::RecorderReactor& reactor, OverlayRecorderConfig config = {});
	/// Stops the poll thread.
	~OverlayRecorder();
	OverlayRecorder(const OverlayRecorder&) = delete;
	OverlayRecorder& operator=(const OverlayRecorder&) = delete;

	/// Catalog ids the recorder consumes.
	[[nodiscard]] std::vector<std::string> RequiredStreams() const;
	/// Sink to subscribe to the RequiredStreams; feeds the query engine and the raw frame-time series.
	[[nodiscard]] msr::IEventSink& Sink();
	/// Declares the streams in the engine and registers the queries; `catalogToStream` maps required catalog ids.
	void ResolveStreams(const std::unordered_map<std::string, msr::StreamId>& catalogToStream,
						const std::unordered_map<std::uint32_t, msr::StreamAggregationBinding>& bindings);
	/// Selects the locked presenter process (0 clears); the engine is cleared when the pid changes.
	void SetPresenterPid(std::uint32_t pid);
	/// Runs one poll and publishes its points now (the poll thread does this every pollPeriod).
	void PollNow();
	/// Updates the panel visibility.
	void SetVisible(bool visible);
	/// Pids of the open overlay connections.
	[[nodiscard]] std::vector<std::uint32_t> GetConnectedPids() const;
	/// Counter snapshot.
	[[nodiscard]] OverlayChannelStats Stats() const;
	/// The channel handler to register with the reactor.
	[[nodiscard]] ipc::IChannelHandler& ChannelHandler();
private:
	/// Implementation (handler, engine, poll thread).
	struct Impl_;
	/// Hidden state.
	std::unique_ptr<Impl_> impl_;
};
} // namespace pmon::lin::ovl
