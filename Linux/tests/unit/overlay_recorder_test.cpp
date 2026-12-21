// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "overlay_raw_peer.h"
#include <OverlayRecorder.h>

#include <OverlayProto.h>
#include <OverlayChannelClient.h>
#include <SeriesStore.h>

#include <CommonUtilities/MonotonicClock.h>
#include <InjectedFramework/ModuleServices.h>
#include <Ipc/ClientRuntime.h>
#include <Ipc/RecorderReactor.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <bit>

#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ipc = pmon::lin::ipc;
namespace ovl = pmon::lin::ovl;
namespace msr = pmon::lin::msr;
namespace ifr = pmon::lin::ifr;

using overlay_test::RawOverlayPeer;
using overlay_test::ReceivedOverlay;
using overlay_test::WaitFor;

namespace {
/// Series ids authored by the recorder (OverlayRecorder.cpp).
constexpr uint16_t kAvgId = 6;
constexpr uint16_t kRawId = 7;
constexpr std::size_t kSeriesCount = 8;
/// Number of polled series (ids 0 through kAvgId).
constexpr std::size_t kPolledCount = 7;
/// Polled series on the shared record sent every pollPeriod (ids 0 through 5); the average has its own record.
constexpr std::size_t kSharedCount = 6;
/// Stream ids the fixture resolves.
constexpr uint32_t kFrameTimeStream = 5;
constexpr uint32_t kSwapchainStream = 6;

/// Everything one raw peer received so far.
struct Accumulated
{
	std::vector<ovl::OverlayControl> controls;
	std::vector<ovl::SeriesSchema> schemas;
	std::vector<ovl::SeriesPoints> points;
	std::vector<ovl::SeriesClear> clears;

	/// Moves what `peer` has queued into this record.
	void Collect(const RawOverlayPeer& peer)
	{
		const ReceivedOverlay received = peer.Drain();
		controls.insert(controls.end(), received.controls.begin(), received.controls.end());
		schemas.insert(schemas.end(), received.schemas.begin(), received.schemas.end());
		points.insert(points.end(), received.points.begin(), received.points.end());
		clears.insert(clears.end(), received.clears.begin(), received.clears.end());
	}
	/// Records holding exactly one point of series `seriesId`.
	[[nodiscard]] std::size_t SinglePointRecords(const uint16_t seriesId) const
	{
		return (std::size_t)std::ranges::count_if(points, [&](const ovl::SeriesPoints& record) {
			return record.points.Size() == 1 && record.points.Items().front().seriesId == seriesId;
		});
	}
	/// Records that carry every shared polled series (one per readout poll).
	[[nodiscard]] std::size_t PollRecords() const
	{
		return (std::size_t)std::ranges::count_if(
			points, [](const ovl::SeriesPoints& record) { return record.points.Size() == kSharedCount; });
	}
	/// Point of the newest record holding one average point; Missing when none arrived.
	[[nodiscard]] ovl::SeriesPoint LastAverage() const
	{
		for (auto record = points.rbegin(); record != points.rend(); ++record) {
			if (record->points.Size() == 1 && record->points.Items().front().seriesId == kAvgId) {
				return record->points.Items().front();
			}
		}
		return ovl::SeriesPoint{};
	}
	/// SeriesClear records for `seriesId`.
	[[nodiscard]] std::size_t Clears(const uint16_t seriesId) const
	{
		return (std::size_t)std::ranges::count_if(
			clears, [&](const ovl::SeriesClear& clear) { return clear.seriesId == seriesId; });
	}
};

/// Reactor with the overlay recorder registered and the streams resolved.
struct RecorderFixture
{
	RecorderFixture()
		: recorder(reactor, pmon::lin::ovl::OverlayRecorderConfig{.pollPeriod = std::chrono::hours(1),
																  .graphPollPeriod = std::chrono::hours(2)})
	{
		reactor.AddHandler(recorder.ChannelHandler());
		reactor.Start();
		std::unordered_map<std::string, msr::StreamId> streams;
		std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings;
		const std::vector<std::string> required = recorder.RequiredStreams();
		for (std::size_t i = 0; i < required.size(); ++i) {
			const msr::StreamId id{(std::uint32_t)i + 1};
			streams.emplace(required[i], id);
			bindings.emplace(id.value, i == 4	? msr::aggb::kFrameEssentialAnchor
									   : i == 5 ? msr::aggb::kFrameEssentialUInt64
												: msr::aggb::kSegmentHold);
		}
		recorder.ResolveStreams(streams, bindings);
	}
	~RecorderFixture() { reactor.Stop(); }
	RecorderFixture(const RecorderFixture&) = delete;
	RecorderFixture& operator=(const RecorderFixture&) = delete;

	/// Delivers `#swapchain_handle` of `group` (chain `chain`) at `timestampNs`.
	void Swapchain(const uint32_t group, const uint64_t chain, const int64_t timestampNs)
	{
		recorder.Sink().OnEvent(msr::StreamEvent{.groupId = msr::GroupId{group},
												 .streamId = msr::StreamId{kSwapchainStream},
												 .timestampNs = msr::TimestampNs{(uint64_t)timestampNs},
												 .value = chain});
	}
	/// Delivers `#presented_frame_time` of `group` at `timestampNs`.
	void FrameTime(const uint32_t group, const double value, const int64_t timestampNs)
	{
		recorder.Sink().OnEvent(msr::StreamEvent{.groupId = msr::GroupId{group},
												 .streamId = msr::StreamId{kFrameTimeStream},
												 .timestampNs = msr::TimestampNs{(uint64_t)timestampNs},
												 .value = value});
	}

	ipc::RecorderReactor reactor;
	pmon::lin::ovl::OverlayRecorder recorder;
};

/// A time inside the poll window (now - 300 ms).
int64_t InWindow_() { return pmon::lin::util::MonotonicNowNs() - 300'000'000; }

/// Sleeps until the monotonic clock reads `targetNs`.
void SleepUntil_(const int64_t targetNs)
{
	const int64_t remainingNs = targetNs - (int64_t)pmon::lin::util::MonotonicNowNs();
	if (remainingNs > 0) {
		std::this_thread::sleep_for(std::chrono::nanoseconds(remainingNs));
	}
}
} // namespace

TEST_CASE("overlay recorder publishes polled and raw series to the locked presenter",
		  "[unit][ci][overlay][overlay_recorder]")
{
	RecorderFixture fixture;
	RawOverlayPeer peer(fixture.reactor.SocketSpec());
	REQUIRE(WaitFor([&] { return fixture.recorder.GetConnectedPids().size() == 1; }));
	Accumulated got;

	SECTION("full state arrives when the connection is the locked presenter")
	{
		fixture.recorder.SetPresenterPid(peer.Pid());
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return !got.clears.empty();
		}));
		REQUIRE(got.controls.size() == 1);
		CHECK(got.controls.front().isPresenter == 1);
		REQUIRE(got.schemas.size() == 1);
		const std::vector<ovl::SeriesDescriptor>& series = got.schemas.front().series.Items();
		REQUIRE(series.size() == kSeriesCount);
		CHECK(series[0].token.Str() == "frame_time");
		CHECK(series[1].token.Str() == "fps");
		CHECK(series[kAvgId].token.Str() == "frame_time_avg");
		CHECK(series[kAvgId].role == (uint8_t)ovl::SeriesRole::Graph);
		CHECK(series[kAvgId].periodNs == 7'200'000'000'000ull); // graphPollPeriod (2 h in this fixture)
		CHECK(series[kRawId].token.Str() == "frame_time_raw");
		CHECK(series[kRawId].role == (uint8_t)ovl::SeriesRole::Graph);
		CHECK(series[kRawId].periodNs == 0);
		CHECK(series[0].role == (uint8_t)ovl::SeriesRole::Readout);
		CHECK(series[0].periodNs == 3'600'000'000'000ull);
		CHECK(got.clears.front().seriesId == ovl::kSeriesClearAll);
	}
	SECTION("one record per raw event of the active chain, one per poll, and a clear when the chain changes")
	{
		fixture.recorder.SetPresenterPid(peer.Pid());
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return !got.clears.empty();
		}));

		// Before any chain has a present in the router window, raw events are dropped.
		const int64_t base = InWindow_();
		// This chain-10 present is 400 ms before base, so it is still inside the window [base - 500 ms, base).
		fixture.Swapchain(20, 10, base - 400'000'000);
		fixture.FrameTime(20, 8.0, base - 400'000'000);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		got.Collect(peer);
		CHECK(got.SinglePointRecords(kRawId) == 0);

		// The first raw event of chain 10 decides chain 10 at its own time, forwards, and clears the raw graph
		// series once.
		fixture.Swapchain(1, 10, base);
		fixture.FrameTime(1, 8.0, base);
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.SinglePointRecords(kRawId) == 1;
		}));
		CHECK(got.Clears(kRawId) == 1);

		// One poll posts every polled series once. The chain is unchanged, so the raw series is not cleared again.
		fixture.recorder.PollNow();
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.PollRecords() == 1;
		}));
		CHECK(got.Clears(kRawId) == 1);
		const ovl::SeriesPoints& poll = *std::ranges::find_if(
			got.points, [](const ovl::SeriesPoints& record) { return record.points.Size() == kSharedCount; });
		for (std::size_t i = 0; i < kSharedCount; ++i) {
			CHECK(poll.points.Items()[i].seriesId == i);
		}
		// Frame time is the mean of the window; gauges had no data.
		CHECK(poll.points.Items()[0].tag == (uint8_t)ovl::SeriesTag::Double);
		CHECK(std::bit_cast<double>(poll.points.Items()[0].payload) == 8.0);
		CHECK(poll.points.Items()[2].tag == (uint8_t)ovl::SeriesTag::Missing);
		// The average window [now - 200 ms, now - 50 ms) holds no sample: the only one is 300 ms old.
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.SinglePointRecords(kAvgId) == 1;
		}));
		CHECK(got.LastAverage().tag == (uint8_t)ovl::SeriesTag::Missing);

		// Raw events of chain 10 forward one record each (three in all with the first); another chain's events do not.
		fixture.Swapchain(2, 10, base + 1000);
		fixture.FrameTime(2, 9.0, base + 1000);
		fixture.Swapchain(3, 10, base + 2000);
		fixture.FrameTime(3, 10.0, base + 2000);
		fixture.Swapchain(4, 20, base + 3000);
		fixture.FrameTime(4, 99.0, base + 3000);
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.SinglePointRecords(kRawId) == 3;
		}));
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		got.Collect(peer);
		CHECK(got.SinglePointRecords(kRawId) == 3);
		// Raw points are published at their event time plus the configured raw offset, so they line up with the
		// average.
		const int64_t rawShift = ovl::OverlayRecorderConfig{}.frameTimeRawOffsetNs;
		CHECK(std::ranges::any_of(got.points, [&](const ovl::SeriesPoints& record) {
			return record.points.Size() == 1 && record.points.Items().front().seriesId == kRawId &&
				   record.points.Items().front().timestampNs == base + 1000 + rawShift;
		}));

		// Chain 20 becomes the most presented one: the next poll clears the raw series again.
		for (uint32_t i = 0; i < 6; ++i) {
			fixture.Swapchain(10 + i, 20, base + 4000 + i);
		}
		fixture.recorder.PollNow();
		// The clear is posted before the poll's points, so wait for both before checking either.
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.Clears(kRawId) == 2 && got.PollRecords() == 2;
		}));
		CHECK(got.PollRecords() == 2);
		CHECK(fixture.recorder.Stats().pointsPosted == 3 + kPolledCount * 2);
	}
	SECTION("the average line is the mean of the frame times in [now - 200 ms, now - 50 ms)")
	{
		fixture.recorder.SetPresenterPid(peer.Pid());
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return !got.clears.empty();
		}));
		// 300 ms old: outside the window. 120 ms old: inside it. 20 ms old: too new, after the window end. So the
		// average is exactly 12.
		const int64_t now = (int64_t)pmon::lin::util::MonotonicNowNs();
		fixture.Swapchain(30, 10, now - 300'000'000);
		fixture.FrameTime(30, 8.0, now - 300'000'000);
		fixture.Swapchain(31, 10, now - 120'000'000);
		fixture.FrameTime(31, 12.0, now - 120'000'000);
		fixture.Swapchain(32, 10, now - 20'000'000);
		fixture.FrameTime(32, 99.0, now - 20'000'000);
		fixture.recorder.PollNow();
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.SinglePointRecords(kAvgId) == 1;
		}));
		const ovl::SeriesPoint average = got.LastAverage();
		REQUIRE(average.tag == (uint8_t)ovl::SeriesTag::Double);
		CHECK(std::bit_cast<double>(average.payload) == 12.0);
	}
	SECTION("a refused post forces a full-state resync before points flow again")
	{
		fixture.recorder.SetPresenterPid(peer.Pid());
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return !got.clears.empty();
		}));
		const std::size_t schemasBefore = got.schemas.size();

		// The peer stops reading; the reactor queue fills and refuses posts.
		for (int i = 0; i < 6000 && fixture.recorder.Stats().postFailures == 0; ++i) {
			fixture.recorder.PollNow();
		}
		REQUIRE(fixture.recorder.Stats().postFailures > 0);
		CHECK(fixture.recorder.Stats().resyncs == 0);

		// Once the peer drains, the next publish resyncs (control, schema, clear all) and resumes points.
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			fixture.recorder.PollNow();
			return fixture.recorder.Stats().resyncs >= 1;
		}));
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.schemas.size() > schemasBefore && got.clears.size() >= 2;
		}));
		CHECK(got.Clears(ovl::kSeriesClearAll) >= 2);
		const uint64_t posted = fixture.recorder.Stats().pointsPosted;
		fixture.recorder.PollNow();
		CHECK(fixture.recorder.Stats().pointsPosted == posted + kPolledCount);
	}
}

TEST_CASE("average frame time is a box that rises at the spike time plus the grace offset",
		  "[unit][ci][overlay][overlay_recorder]")
{
	RecorderFixture fixture;
	RawOverlayPeer peer(fixture.reactor.SocketSpec());
	REQUIRE(WaitFor([&] { return fixture.recorder.GetConnectedPids().size() == 1; }));
	Accumulated got;
	fixture.recorder.SetPresenterPid(peer.Pid());
	REQUIRE(WaitFor([&] {
		got.Collect(peer);
		return !got.clears.empty();
	}));

	// The router decides the chain at each raw event's own time from the presents before it. A chain-10 present
	// 910 ms before t0 is therefore in the window of the first frame below, and chain 10 stays in force for the run.
	const int64_t t0 = (int64_t)pmon::lin::util::MonotonicNowNs();
	fixture.Swapchain(1, 10, t0 - 910'000'000);

	// Frames of 1 ms every 10 ms from 900 ms to 30 ms before t0, then one spike of 100 at T = t0. With d = 50 ms and
	// L = 150 ms, the spike is in the window [now - 200 ms, now - 50 ms) only for polls between T + 50 ms and
	// T + 200 ms.
	uint32_t group = 100;
	std::size_t frames = 0;
	for (int64_t ts = t0 - 900'000'000; ts <= t0 - 30'000'000; ts += 10'000'000) {
		fixture.Swapchain(group, 10, ts);
		fixture.FrameTime(group, 1.0, ts);
		++group;
		++frames;
	}
	fixture.Swapchain(group, 10, t0);
	fixture.FrameTime(group, 100.0, t0);
	++frames;

	// Polls the average now and returns its point.
	auto pollAverage = [&]() {
		got.Collect(peer);
		const std::size_t known = got.SinglePointRecords(kAvgId);
		fixture.recorder.PollNow();
		REQUIRE(WaitFor([&] {
			got.Collect(peer);
			return got.SinglePointRecords(kAvgId) == known + 1;
		}));
		return got.LastAverage();
	};

	// Before T + d the spike is not yet in the window: only the 1 ms frames are averaged.
	const ovl::SeriesPoint before = pollAverage();
	REQUIRE(before.tag == (uint8_t)ovl::SeriesTag::Double);
	CHECK(std::bit_cast<double>(before.payload) == 1.0);

	// Between T + d and T + d + L the spike is in the window, so the average has risen above the baseline.
	SleepUntil_(t0 + 100'000'000);
	const ovl::SeriesPoint rising = pollAverage();
	REQUIRE(rising.tag == (uint8_t)ovl::SeriesTag::Double);
	CHECK(std::bit_cast<double>(rising.payload) > 2.0);

	// After T + d + L the spike has left the window, and no frame is newer than t0, so the window holds nothing.
	SleepUntil_(t0 + 250'000'000);
	const ovl::SeriesPoint falling = pollAverage();
	CHECK(falling.tag == (uint8_t)ovl::SeriesTag::Missing);

	// The raw spike is published at T + d, the same moment the box begins to rise.
	REQUIRE(WaitFor([&] {
		got.Collect(peer);
		return got.SinglePointRecords(kRawId) == frames;
	}));
	CHECK(std::ranges::any_of(got.points, [&](const ovl::SeriesPoints& record) {
		return record.points.Size() == 1 && record.points.Items().front().seriesId == kRawId &&
			   record.points.Items().front().timestampNs == t0 + ovl::kFrameTimeAverageOffsetNs &&
			   std::bit_cast<double>(record.points.Items().front().payload) == 100.0;
	}));
}

TEST_CASE("overlay recorder sends full state to a client that connects after the lock",
		  "[unit][ci][overlay][overlay_recorder]")
{
	RecorderFixture fixture;
	fixture.recorder.SetPresenterPid((uint32_t)getpid());
	ipc::ClientRuntime runtime(ipc::ClientConfig{
		.socketSpec = fixture.reactor.SocketSpec(),
		.api = ipc::GraphicsApi::Vulkan,
		.build = ipc::LocalBuildIdentity(),
	});
	ovl::SeriesStore series;
	ovl::OverlayChannelClient client(ifr::ControlChannel(runtime, ipc::ChannelKind::Overlay), series);
	REQUIRE(WaitFor([&] { return client.DrainLatest().isPresenter; }));
	REQUIRE(WaitFor([&] { return series.Counters().schemas == 1 && series.Counters().clears >= 1; }));
	CHECK(series.Frame().All().size() == kSeriesCount);
	CHECK(series.Frame().Find("frame_time_raw") != nullptr);

	// Polled points reach the replica.
	fixture.recorder.PollNow();
	REQUIRE(WaitFor([&] { return series.Counters().pointsApplied >= kPolledCount; }));
	CHECK(series.Counters().unknownPoints == 0);
	CHECK(series.Frame().Find("gpu_util")->stats.missing == 1);
}
