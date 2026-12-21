// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "OverlayChannelHandler.h"
#include "overlay_raw_peer.h"
#include <OverlayProto.h>
#include <OverlayChannelClient.h>

#include "unit_test_helpers.h"
#include <SeriesStore.h>

#include <InjectedFramework/ModuleServices.h>

#include <Ipc/ClientRuntime.h>
#include <Ipc/RecorderReactor.h>
#include <Ipc/PacketCodec.h>

#include <bit>

#include <catch2/catch_test_macros.hpp>

#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ipc = pmon::lin::ipc;
namespace ovl = pmon::lin::ovl;
namespace ifr = pmon::lin::ifr;
namespace chro = std::chrono;
namespace ui = pmon::lin::ui;

using overlay_test::RawOverlayPeer;
using overlay_test::ReceivedOverlay;
using overlay_test::WaitFor;

namespace {
/// Wire form of a bare array count (no elements follow).
struct RawCount
{
	/// Declared element count.
	uint16_t count = 5;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(count);
	}
};

/// Started reactor with an overlay handler.
struct OverlayRecorder
{
	OverlayRecorder()
	{
		reactor.AddHandler(overlay);
		reactor.Start();
	}
	~OverlayRecorder() { reactor.Stop(); }
	OverlayRecorder(const OverlayRecorder&) = delete;
	OverlayRecorder& operator=(const OverlayRecorder&) = delete;

	ipc::RecorderReactor reactor;
	ovl::OverlayChannelHandler overlay{reactor};
};

using unit_test::ClientConfigFor;

/// The Overlay control channel of `runtime`.
[[nodiscard]] ifr::ControlChannel OverlayChannel_(ipc::ClientRuntime& runtime)
{
	return ifr::ControlChannel(runtime, ipc::ChannelKind::Overlay);
}
} // namespace

/// Series point with `value` for series `seriesId`.
ovl::SeriesPoint DoublePoint_(const uint16_t seriesId, const int64_t timestampNs, const double value)
{
	return ovl::SeriesPoint{.seriesId = seriesId,
							.timestampNs = timestampNs,
							.tag = (uint8_t)ovl::SeriesTag::Double,
							.payload = std::bit_cast<std::uint64_t>(value)};
}

TEST_CASE("overlay series records round-trip at their maximum counts", "[unit][ci][overlay][overlay_proto]")
{
	SECTION("a full schema")
	{
		ovl::SeriesSchema schema;
		for (std::size_t i = 0; i < ovl::kMaxSeries; ++i) {
			REQUIRE(schema.series.Push(ovl::SeriesDescriptor{
				.seriesId = (uint16_t)i,
				.token = ipc::BoundedString<ovl::kSeriesTokenBytes>(
					std::string(ovl::kSeriesTokenBytes, (char)('a' + i % 26))),
				.kind = (uint8_t)ovl::SeriesTag::Enum,
				.role = (uint8_t)ovl::SeriesRole::Graph,
				.periodNs = 100'000'000ull + i,
				.enumId = (uint32_t)(7 + i),
			}));
		}
		CHECK_FALSE(schema.series.Push(ovl::SeriesDescriptor{}));
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
			ipc::PacketHeader{.channel = ipc::ChannelKind::Overlay, .messageType = ovl::kOverlaySeriesSchema}, schema);
		CHECK(bytes.size() <= ipc::MaxDatagramBytes(ipc::ChannelKind::Overlay));
		ipc::PacketReader reader(bytes);
		(void)reader.Read<ipc::PacketHeader>();
		const ovl::SeriesSchema decoded = reader.Read<ovl::SeriesSchema>();
		reader.ExpectEnd();
		REQUIRE(decoded.series.Size() == ovl::kMaxSeries);
		const ovl::SeriesDescriptor& last = decoded.series.Items().back();
		CHECK(last.seriesId == ovl::kMaxSeries - 1);
		CHECK(last.token.Size() == ovl::kSeriesTokenBytes);
		CHECK(last.token == schema.series.Items().back().token);
		CHECK(last.kind == (uint8_t)ovl::SeriesTag::Enum);
		CHECK(last.role == (uint8_t)ovl::SeriesRole::Graph);
		CHECK(last.periodNs == 100'000'000ull + ovl::kMaxSeries - 1);
		CHECK(last.enumId == 7 + ovl::kMaxSeries - 1);
	}
	SECTION("a full points record")
	{
		ovl::SeriesPoints points;
		for (std::size_t i = 0; i < ovl::kMaxPointsPerRecord; ++i) {
			REQUIRE(points.points.Push(ovl::SeriesPoint{.seriesId = (uint16_t)i,
														.timestampNs = -5 + (int64_t)i,
														.tag = (uint8_t)ovl::SeriesTag::UInt64,
														.payload = 0xFFFF'FFFF'0000'0000ull + i}));
		}
		CHECK_FALSE(points.points.Push(ovl::SeriesPoint{}));
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
			ipc::PacketHeader{.channel = ipc::ChannelKind::Overlay, .messageType = ovl::kOverlaySeriesPoints}, points);
		CHECK(bytes.size() <= ipc::MaxDatagramBytes(ipc::ChannelKind::Overlay));
		ipc::PacketReader reader(bytes);
		(void)reader.Read<ipc::PacketHeader>();
		const ovl::SeriesPoints decoded = reader.Read<ovl::SeriesPoints>();
		reader.ExpectEnd();
		REQUIRE(decoded.points.Size() == ovl::kMaxPointsPerRecord);
		CHECK(decoded.points.Items().front().timestampNs == -5);
		CHECK(decoded.points.Items().back().payload == 0xFFFF'FFFF'0000'0000ull + ovl::kMaxPointsPerRecord - 1);
		CHECK(decoded.points.Items().back().tag == (uint8_t)ovl::SeriesTag::UInt64);
	}
	SECTION("clear and double payload bits")
	{
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
			ipc::PacketHeader{.channel = ipc::ChannelKind::Overlay, .messageType = ovl::kOverlaySeriesClear},
			ovl::SeriesClear{});
		ipc::PacketReader reader(bytes);
		(void)reader.Read<ipc::PacketHeader>();
		CHECK(reader.Read<ovl::SeriesClear>().seriesId == ovl::kSeriesClearAll);
		reader.ExpectEnd();
		CHECK(std::bit_cast<double>(std::bit_cast<std::uint64_t>(-12.625)) == -12.625);
	}
}

TEST_CASE("bounded arrays refuse a count above capacity before decoding elements", "[unit][ci][overlay][overlay_proto]")
{
	using Array = ipc::BoundedArray<uint32_t, 4>;
	Array array;
	for (uint32_t i = 0; i < 4; ++i) {
		CHECK(array.Push(i));
	}
	CHECK_FALSE(array.Push(9));
	const std::vector<std::byte> good = ipc::EncodePacketToVector(ipc::PacketHeader{}, array);
	ipc::PacketReader goodReader(good);
	(void)goodReader.Read<ipc::PacketHeader>();
	CHECK(goodReader.Read<Array>().Size() == 4);

	// A count of 5 with no element bytes: rejected on the count alone.
	const std::vector<std::byte> bad = ipc::EncodePacketToVector(ipc::PacketHeader{}, RawCount{});
	ipc::PacketReader badReader(bad);
	(void)badReader.Read<ipc::PacketHeader>();
	CHECK_THROWS(badReader.Read<Array>());
}

TEST_CASE("overlay channel handler routes series points only to the locked presenter pid",
		  "[unit][ci][overlay][overlay_proto]")
{
	OverlayRecorder recorder;
	RawOverlayPeer presenter(recorder.reactor.SocketSpec());
	RawOverlayPeer bystander(recorder.reactor.SocketSpec());
	REQUIRE(WaitFor([&] { return recorder.overlay.GetConnectedPids().size() == 2; }));

	// Without a presenter, nothing is delivered.
	ovl::SeriesPoints one;
	one.points.Push(DoublePoint_(1, 10, 1.0));
	CHECK(recorder.overlay.PostSeriesPoints(one));
	std::this_thread::sleep_for(chro::milliseconds(20));
	CHECK(recorder.overlay.Stats().pointsPosted == 0);

	recorder.overlay.SetPresenterPid(presenter.Pid());
	CHECK(presenter.WaitForControl().isPresenter == 1);
	ovl::SeriesPoints forty;
	forty.points.Push(DoublePoint_(1, 20, 42.0));
	CHECK(recorder.overlay.PostSeriesPoints(forty));
	std::vector<ovl::SeriesPoints> points;
	REQUIRE(WaitFor([&] {
		const ReceivedOverlay received = presenter.Drain();
		points.insert(points.end(), received.points.begin(), received.points.end());
		return !points.empty();
	}));
	CHECK(std::bit_cast<double>(points.back().points.Items().front().payload) == 42.0);
	{
		const ovl::OverlayChannelStats posted = recorder.overlay.Stats();
		REQUIRE(posted.newest.size() == 1);
		CHECK(posted.newest.front().seriesId == 1);
		CHECK(std::bit_cast<double>(posted.newest.front().payload) == 42.0);
	}

	// The bystander is never told it is the locked presenter and receives no series points.
	std::this_thread::sleep_for(chro::milliseconds(50));
	const ReceivedOverlay bystanderReceived = bystander.Drain();
	CHECK(bystanderReceived.controls.empty());
	CHECK(bystanderReceived.points.empty());

	// Moving the lock demotes the previous presenter and promotes the new one; clearing it demotes again.
	recorder.overlay.SetPresenterPid(bystander.Pid());
	CHECK(presenter.WaitForControl().isPresenter == 0);
	CHECK(bystander.WaitForControl().isPresenter == 1);
	recorder.overlay.SetPresenterPid(0);
	CHECK(bystander.WaitForControl().isPresenter == 0);
	std::this_thread::sleep_for(chro::milliseconds(50));
	const ReceivedOverlay presenterReceived = presenter.Drain();
	CHECK(presenterReceived.controls.empty());
	CHECK(presenterReceived.points.empty());

	const ovl::OverlayChannelStats stats = recorder.overlay.Stats();
	CHECK(stats.connections == 2);
	CHECK(stats.pointsPosted == 1);
	CHECK(stats.postFailures == 0);
	CHECK(stats.controlPosted == 4);

	bystander.Close();
	REQUIRE(WaitFor([&] { return recorder.overlay.GetConnectedPids() == std::vector<uint32_t>{presenter.Pid()}; }));
	presenter.Close();
	REQUIRE(WaitFor([&] { return recorder.overlay.GetConnectedPids().empty(); }));
	CHECK(recorder.overlay.Stats().openConnections == 0);
}

TEST_CASE("overlay channel handler keeps a refused demotion until it is delivered or the connection closes",
		  "[unit][ci][overlay][overlay_proto]")
{
	OverlayRecorder recorder;
	// A connection the reactor does not hold refuses every post, the same as a full send queue does.
	ipc::ConnectionInfo connection{};
	connection.connectionId = 0x7fff'0001;
	connection.pid = 321;
	recorder.overlay.OnConnected(connection);

	// Locking the connection is refused, so nothing counts as posted and the refusal is counted as a failure.
	recorder.overlay.SetPresenterPid(321);
	CHECK(recorder.overlay.Stats().controlPosted == 0);
	CHECK(recorder.overlay.Stats().postFailures == 1);

	// Moving the lock refuses the demotion of the old presenter; it stays pending instead of being forgotten.
	recorder.overlay.SetPresenterPid(654);
	CHECK(recorder.overlay.Stats().postFailures == 2);

	// The next series post retries the demotion, and the refusal is counted again.
	CHECK(recorder.overlay.PostSeriesPoints(ovl::SeriesPoints{}));
	CHECK(recorder.overlay.Stats().postFailures == 3);

	// Once the connection closes it can take no demotion, so later posts no longer retry it.
	recorder.overlay.OnDisconnected(connection);
	CHECK(recorder.overlay.PostSeriesPoints(ovl::SeriesPoints{}));
	CHECK(recorder.overlay.Stats().postFailures == 3);
}

TEST_CASE("overlay channel client keeps only the newest recorder values", "[unit][ci][overlay][overlay_proto]")
{
	SECTION("an unconfigured runtime disables the client")
	{
		ipc::ClientRuntime runtime(ipc::ClientConfig{});
		ovl::SeriesStore series;
		ovl::OverlayChannelClient client(OverlayChannel_(runtime), series);
		CHECK(client.DrainLatest().status == ovl::OverlayChannelStatus::Disabled);
	}
	SECTION("an unreachable listener fails once")
	{
		ipc::ClientRuntime runtime(ClientConfigFor("@pmon/unit-test-no-overlay-listener/0"));
		ovl::SeriesStore series;
		ovl::OverlayChannelClient client(OverlayChannel_(runtime), series);
		CHECK(client.DrainLatest().status == ovl::OverlayChannelStatus::Failed);
		CHECK(client.DrainLatest().status == ovl::OverlayChannelStatus::Failed);
		CHECK(client.DrainLatest().transport == ipc::ClientChannelState::ConnectFailed);
	}
	SECTION("a connected client applies series records and drains control")
	{
		OverlayRecorder recorder;
		recorder.overlay.SetPresenterPid((uint32_t)getpid());
		ipc::ClientRuntime runtime(ClientConfigFor(recorder.reactor.SocketSpec()));
		ovl::SeriesStore series;
		ovl::OverlayChannelClient client(OverlayChannel_(runtime), series);
		REQUIRE(WaitFor([&] { return client.DrainLatest().status == ovl::OverlayChannelStatus::Connected; }));
		REQUIRE(WaitFor([&] { return client.DrainLatest().isPresenter; }));

		ovl::SeriesSchema schema;
		schema.series.Push(ovl::SeriesDescriptor{
			.seriesId = 3, .token = ipc::BoundedString<ovl::kSeriesTokenBytes>(std::string("gpu_util"))});
		REQUIRE(recorder.overlay.PostSchemaTo(recorder.overlay.PresenterConnections().front(), schema));
		for (double value = 1.0; value <= 5.0; value += 1.0) {
			ovl::SeriesPoints points;
			points.points.Push(DoublePoint_(3, (int64_t)value * 1000, value));
			points.points.Push(DoublePoint_(9, 1, 0.0));
			CHECK(recorder.overlay.PostSeriesPoints(points));
		}
		recorder.overlay.SetVisible(false);
		REQUIRE(WaitFor([&] { return series.Counters().pointRecords == 5 && !client.DrainLatest().visible; }));
		const ui::SeriesFrame frame = series.Frame();
		const ui::SeriesSnapshot* gpu = frame.Find("gpu_util");
		REQUIRE(gpu != nullptr);
		CHECK(gpu->Newest() == 5.0);
		CHECK(series.Counters().unknownPoints == 5);
		CHECK(client.DrainLatest().isPresenter);

		recorder.overlay.SetPresenterPid(0);
		REQUIRE(WaitFor([&] { return !client.DrainLatest().isPresenter; }));
	}
	SECTION("a client connected before the lock becomes the locked presenter only once the recorder locks it")
	{
		OverlayRecorder recorder;
		ipc::ClientRuntime runtime(ClientConfigFor(recorder.reactor.SocketSpec()));
		ovl::SeriesStore series;
		ovl::OverlayChannelClient client(OverlayChannel_(runtime), series);
		REQUIRE(WaitFor([&] { return client.DrainLatest().status == ovl::OverlayChannelStatus::Connected; }));
		REQUIRE(WaitFor([&] { return recorder.overlay.GetConnectedPids().size() == 1; }));
		std::this_thread::sleep_for(chro::milliseconds(50));
		CHECK_FALSE(client.DrainLatest().isPresenter);
		recorder.overlay.SetPresenterPid((uint32_t)getpid());
		REQUIRE(WaitFor([&] { return client.DrainLatest().isPresenter; }));
	}
}

TEST_CASE("overlay channel client starts over as the child after fork", "[unit][ci][overlay][overlay_proto][fork]")
{
	SECTION("connected parent: the child reconnects as itself and never draws on the parent's targeting")
	{
		OverlayRecorder recorder;
		recorder.overlay.SetPresenterPid((uint32_t)getpid());
		ipc::ClientRuntime runtime(ClientConfigFor(recorder.reactor.SocketSpec()));
		ovl::SeriesStore series;
		ovl::OverlayChannelClient client(OverlayChannel_(runtime), series);
		REQUIRE(WaitFor([&] { return client.DrainLatest().isPresenter; }));
		ovl::SeriesSchema schema;
		schema.series.Push(ovl::SeriesDescriptor{
			.seriesId = 1, .token = ipc::BoundedString<ovl::kSeriesTokenBytes>(std::string("fps"))});
		REQUIRE(recorder.overlay.PostSchemaTo(recorder.overlay.PresenterConnections().front(), schema));
		REQUIRE(WaitFor([&] { return series.Counters().schemas == 1; }));

		const pid_t child = fork();
		if (child == 0) {
			bool ok = false;
			for (int attempt = 0; attempt < 300 && !ok; ++attempt) {
				const ovl::OverlayChannelState& state = client.DrainLatest();
				// The inherited series replica is dropped.
				if (state.forkResets != 1 || series.Frame().Find("fps") != nullptr || state.isPresenter) {
					_exit(1);
				}
				ok = state.status == ovl::OverlayChannelStatus::Connected;
				std::this_thread::sleep_for(chro::milliseconds(10));
			}
			_exit(ok ? 0 : 2);
		}
		REQUIRE(child > 0);
		REQUIRE(WaitFor([&] {
			const std::vector<uint32_t> pids = recorder.overlay.GetConnectedPids();
			return std::ranges::find(pids, (uint32_t)child) != pids.end();
		}));
		int status = 0;
		REQUIRE(waitpid(child, &status, 0) == child);
		REQUIRE(WIFEXITED(status));
		CHECK(WEXITSTATUS(status) == 0);

		// The parent's connection and targeting are untouched.
		ovl::SeriesPoints points;
		points.points.Push(DoublePoint_(1, 5, 2.0));
		CHECK(recorder.overlay.PostSeriesPoints(points));
		REQUIRE(WaitFor([&] { return series.Counters().pointsApplied == 1; }));
		CHECK(client.DrainLatest().forkResets == 0);
		CHECK(client.DrainLatest().isPresenter);
	}
	SECTION("failed parent: the child gets a fresh attempt")
	{
		ipc::ClientRuntime runtime(ClientConfigFor("@pmon/unit-test-no-overlay-listener/1"));
		ovl::SeriesStore series;
		ovl::OverlayChannelClient client(OverlayChannel_(runtime), series);
		REQUIRE(client.DrainLatest().status == ovl::OverlayChannelStatus::Failed);
		const pid_t child = fork();
		if (child == 0) {
			const ovl::OverlayChannelState& state = client.DrainLatest();
			_exit(state.status == ovl::OverlayChannelStatus::Failed && state.forkResets == 1 ? 0 : 1);
		}
		REQUIRE(child > 0);
		int status = 0;
		REQUIRE(waitpid(child, &status, 0) == child);
		REQUIRE(WIFEXITED(status));
		CHECK(WEXITSTATUS(status) == 0);
	}
}
