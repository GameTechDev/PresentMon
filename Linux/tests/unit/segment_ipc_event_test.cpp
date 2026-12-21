// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SegmentIpcEvent.h"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>

namespace ipc = pmon::lin::ipc;
namespace msr = pmon::lin::msr;
namespace ses = pmon::lin::ses;
using Level = pmon::lin::util::log::Level;

TEST_CASE("segment IPC event builds the complete flat field set", "[unit][ci][segment_ipc]")
{
	ipc::RecorderReactorSnapshot reactor{
		.accepted = 7,
		.peerRejected = 0,
		.rejectedProtocol = 0,
		.rejectedBuild = 0,
		.rejectedChannel = 0,
		.protocolErrors = 0,
		.unknownMessages = 2,
		.malformed = 3,
		.oversized = 4,
		.frame = {.sequenceGaps = 0, .maxQueuedBytes = 8192},
		.overlay = {.sendsDropped = 0},
	};
	msr::present::FrameChannelStats frame{
		.connections = 5,
		.presentsReceived = 100,
		.presentsIngested = 90,
		.presentsFiltered = 8,
		.presentsFailed = 2,
		.layerReportedDrops = 0,
		.arbiter =
			{
				.lockMode = msr::present::PresenterLockMode::FirstPresent,
				.locks = 1,
				.denylistedPresents = 6,
			},
		.pids =
			{
				{.pid = 42, .presentsReceived = 60, .presentsIngested = 55},
				{.pid = 43, .presentsReceived = 40, .presentsIngested = 35},
			},
	};
	const ses::SegmentOverlayStats overlay{.connections = 2, .presenterPid = 42};

	const ses::SegmentIpcEvent event = ses::BuildSegmentIpcEvent(
		ses::SegmentIpcContext{
			.segmentIndex = 3,
			.framesWritten = 88,
			.wallSeconds = 1.25,
			.lockedPid = 42,
		},
		reactor, frame, overlay, ses::SegmentIpcCounters{});

	CHECK(event.level == Level::Info);
	CHECK(
		event.fields.JsonBody() ==
		R"json("segment_index":3,"frames_written":88,"wall_s":1.25,"locked_pid":42,"lock_mode":"first_present","locks":1,"accepted":7,"peer_rejected":0,"rejected_protocol":0,"rejected_build":0,"rejected_channel":0,"protocol_errors":0,"unknown_messages":2,"malformed":3,"oversized":4,"frame_connections":5,"presents_received":100,"presents_ingested":90,"presents_filtered":8,"presents_failed":2,"denylisted_presents":6,"layer_reported_drops":0,"undelivered_records":0,"undelivered_by_type":{},"sequence_gaps":0,"max_queued_bytes":8192,"frame_pids":[{"pid":42,"presents_received":60,"presents_ingested":55},{"pid":43,"presents_received":40,"presents_ingested":35}],"overlay_connections":2,"overlay_sends_dropped":0,"overlay_presenter_pid":42)json");
}

TEST_CASE("segment IPC event reports undelivered records as interval deltas per declared type",
		  "[unit][ci][segment_ipc]")
{
	msr::present::FrameChannelStats frame{};
	frame.undeliveredRecords = 9;
	frame.undeliveredByType = {
		{.messageType = 0x0F01, .records = 5},
		{.messageType = 0x0F70, .records = 4},
		{.messageType = 0x0F71, .records = 0},
	};
	ses::SegmentIpcCounters baseline{};
	baseline.undeliveredRecords = 3;
	baseline.undeliveredByType = {
		{.messageType = 0x0F01, .records = 3},
		{.messageType = 0x0F71, .records = 0},
	};

	const ses::SegmentIpcEvent event = ses::BuildSegmentIpcEvent(
		ses::SegmentIpcContext{}, ipc::RecorderReactorSnapshot{}, frame, std::nullopt, baseline);
	const std::string json = event.fields.JsonBody();
	// Growth only: 0x0F01 grew by 2, 0x0F70 was declared inside the interval, 0x0F71 did not grow and is omitted.
	CHECK(json.find(R"("undelivered_records":6,"undelivered_by_type":{"0x0f01":2,"0x0f70":4},)") != std::string::npos);
	CHECK(event.level == Level::Info);
}

TEST_CASE("segment IPC event warns only for unhealthy IPC counters", "[unit][ci][segment_ipc]")
{
	ipc::RecorderReactorSnapshot reactor{};
	msr::present::FrameChannelStats frame{};
	std::optional<ses::SegmentOverlayStats> overlay = ses::SegmentOverlayStats{};
	const ses::SegmentIpcCounters baseline{};

	SECTION("healthy counters are info")
	{
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Info);
	}
	SECTION("layer drops warn")
	{
		frame.layerReportedDrops = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("overlay drops warn")
	{
		reactor.overlay.sendsDropped = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("sequence gaps warn")
	{
		reactor.frame.sequenceGaps = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("peer rejection warns")
	{
		reactor.peerRejected = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("protocol rejection warns")
	{
		reactor.rejectedProtocol = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("build rejection warns")
	{
		reactor.rejectedBuild = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("channel rejection warns")
	{
		reactor.rejectedChannel = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("protocol errors warn")
	{
		reactor.protocolErrors = 1;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
	SECTION("backlog warns only above the recorder backlog threshold")
	{
		reactor.frame.maxQueuedBytes = 8192;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Info);
		reactor.frame.maxQueuedBytes = 8193;
		CHECK(ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline).level == Level::Warn);
	}
}

TEST_CASE("segment IPC event reports interval deltas and nullable identity", "[unit][ci][segment_ipc]")
{
	ses::SegmentIpcCounters baseline{};
	baseline.accepted = 4;
	baseline.rejectedBuild = 1;
	baseline.frameSequenceGaps = 3;
	baseline.overlaySendsDropped = 2;
	baseline.presentsReceived = 10;
	baseline.presentsIngested = 9;
	baseline.denylistedPresents = 1;
	baseline.locks = 1;
	baseline.pids = {{.pid = 42, .presentsReceived = 10, .presentsIngested = 9}};
	ipc::RecorderReactorSnapshot reactor{};
	reactor.accepted = 6;
	reactor.rejectedBuild = 1;
	reactor.frame.sequenceGaps = 3;
	reactor.frame.maxQueuedBytes = 128;
	reactor.overlay.sendsDropped = 2;
	msr::present::FrameChannelStats frame{};
	frame.connections = 6;
	frame.presentsReceived = 15;
	frame.presentsIngested = 14;
	frame.arbiter.denylistedPresents = 1;
	frame.arbiter.locks = 2;
	frame.pids = {
		{.pid = 42, .presentsReceived = 13, .presentsIngested = 12},
		{.pid = 43, .presentsReceived = 2, .presentsIngested = 2},
	};
	const std::optional<ses::SegmentOverlayStats> overlay =
		ses::SegmentOverlayStats{.connections = 3, .presenterPid = 43};

	const ses::SegmentIpcEvent event = ses::BuildSegmentIpcEvent({}, reactor, frame, overlay, baseline);
	const std::string body = event.fields.JsonBody();

	CHECK(event.level == Level::Info);
	CHECK(body.find(R"("segment_index":null)") != std::string::npos);
	CHECK(body.find(R"("locked_pid":null)") != std::string::npos);
	// Counters are growth since the baseline.
	CHECK(body.find(R"("accepted":2)") != std::string::npos);
	CHECK(body.find(R"("locks":1)") != std::string::npos);
	CHECK(body.find(R"("presents_received":5)") != std::string::npos);
	CHECK(body.find(R"("presents_ingested":5)") != std::string::npos);
	CHECK(body.find(R"("denylisted_presents":0)") != std::string::npos);
	CHECK(body.find(R"("sequence_gaps":0)") != std::string::npos);
	// Connection counts are current values.
	CHECK(body.find(R"("frame_connections":6)") != std::string::npos);
	CHECK(body.find(R"("overlay_connections":3)") != std::string::npos);
	// A pid first seen inside the interval reports its whole count.
	CHECK(
		body.find(
			R"("frame_pids":[{"pid":42,"presents_received":3,"presents_ingested":3},{"pid":43,"presents_received":2,"presents_ingested":2}])") !=
		std::string::npos);
}

TEST_CASE("segment IPC event handles a disabled overlay", "[unit][ci][segment_ipc]")
{
	const ses::SegmentIpcEvent event = ses::BuildSegmentIpcEvent(
		{}, ipc::RecorderReactorSnapshot{}, msr::present::FrameChannelStats{}, std::nullopt, ses::SegmentIpcCounters{});

	CHECK(event.fields.JsonBody().find(R"("overlay_connections":0)") != std::string::npos);
	CHECK(event.fields.JsonBody().find(R"("overlay_presenter_pid":0)") != std::string::npos);
}
