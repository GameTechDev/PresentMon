// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "MeasurementIpcTestHelpers.h"

#include <Measurement/Present/FrameChannelHandler.h>
#include <Measurement/Present/PresentProto.h>
#include <Measurement/Present/PresenterArbiter.h>

#include <Ipc/ClientRuntime.h>
#include <Ipc/RecorderReactor.h>

#include "unit_test_helpers.h"
#include <Ipc/IpcSnapshot.h>
#include <Ipc/RawEventPublisher.h>
#include <Ipc/RecordDeclaration.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

namespace ipc = pmon::lin::ipc;
namespace present = pmon::lin::msr::present;
namespace test = pmon::lin::test;

namespace {
using unit_test::WaitFor;

/// Present from `pid` with an explicit status and swapchain.
void Present_(present::FrameChannelHandler& frame, const int pid, const uint64_t swapchainHandle,
			  const present::PresentStatus status = present::PresentStatus::Presented)
{
	frame.HandlePresentObserved(test::FrameConnection(pid), present::PresentObserved{
																.surfaceId = swapchainHandle,
																.startNs = 100,
																.endNs = 200,
																.swapchainHandle = swapchainHandle,
																.status = status,
															});
}
} // namespace

TEST_CASE("Frame channel present-based lock uses the first qualifying present", "[unit][ci][present][present-lock]")
{
	present::FrameChannelHandler frame(0);
	frame.Arbiter().SetPresentBasedLock(true);
	std::atomic<int> notifiedPid{-1};
	frame.SetLockedPidHandler([&](const int pid) { notifiedPid.store(pid); });

	test::ObserveContext(frame, 4242);
	REQUIRE_FALSE(frame.LockedPresenterPid().has_value());
	REQUIRE(notifiedPid.load() == -1);

	Present_(frame, 7777, 0x1000);
	REQUIRE(frame.LockedPresenterPid() == 7777);
	REQUIRE(notifiedPid.load() == 7777);

	Present_(frame, 8888, 0x2000);
	REQUIRE(frame.LockedPresenterPid() == 7777);
}

TEST_CASE("Frame channel arbiter clear resets the presenter", "[unit][ci][present][present-lock]")
{
	present::FrameChannelHandler frame(0);
	frame.Arbiter().SetPresentBasedLock(true);
	Present_(frame, 1234, 0x1000);
	REQUIRE(frame.LockedPresenterPid().has_value());
	frame.Arbiter().Clear();
	REQUIRE_FALSE(frame.LockedPresenterPid().has_value());
}

TEST_CASE("Presenter arbiter skips denylisted helper processes", "[unit][ci][present][present-lock]")
{
	// /proc/<pid>/comm keeps 15 characters, so vulkandriverquery reads back truncated.
	present::PresenterArbiter arbiter([](const int pid) {
		return pid == 100 ? std::string("steamwebhelper") : pid == 101 ? std::string("vulkandriverque") : "game";
	});
	arbiter.SetPresentBasedLock(true);
	CHECK_FALSE(arbiter.OnPresent(100, 0x1000, present::PresentStatus::Presented));
	CHECK_FALSE(arbiter.LockedPid().has_value());
	CHECK_FALSE(arbiter.OnPresent(101, 0x1100, present::PresentStatus::Presented));
	CHECK_FALSE(arbiter.LockedPid().has_value());
	CHECK_FALSE(arbiter.OnPresent(200, 0x2000, present::PresentStatus::Failed));
	CHECK_FALSE(arbiter.LockedPid().has_value());
	CHECK(arbiter.OnPresent(200, 0x2000, present::PresentStatus::Suboptimal));
	CHECK(arbiter.LockedPid() == 200);
	const present::PresenterArbiterStats stats = arbiter.Stats();
	CHECK(stats.denylistedPresents == 2);
	CHECK(stats.locks == 1);
	CHECK(stats.lockMode == present::PresenterLockMode::FirstPresent);
}

TEST_CASE("Frame channel concurrent presents notify a single present-based lock", "[unit][ci][present]")
{
	present::FrameChannelHandler frame(0);
	frame.Arbiter().SetPresentBasedLock(true);
	std::atomic<int> lockNotifications{0};
	frame.SetLockedPidHandler([&](const int) { lockNotifications.fetch_add(1, std::memory_order_relaxed); });

	constexpr int kThreads = 8;
	constexpr int kPresentsPerThread = 100;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&, t] {
			start.arrive_and_wait();
			for (int i = 0; i < kPresentsPerThread; ++i) {
				Present_(frame, 5000 + t, 0x1000 + (uint64_t)t);
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE(frame.LockedPresenterPid().has_value());
	REQUIRE(lockNotifications.load() == 1);
	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.presentsReceived == kThreads * kPresentsPerThread);
	CHECK(stats.presentsFiltered == (kThreads - 1) * kPresentsPerThread);
}

TEST_CASE("Frame channel concurrent presents and lock clears", "[unit][ci][present]")
{
	present::FrameChannelHandler frame(0);
	frame.Arbiter().SetPresentBasedLock(true);

	std::atomic<bool> stop{false};
	std::thread clearer([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			frame.Arbiter().Clear();
		}
	});
	std::vector<std::thread> producers;
	for (int t = 0; t < 6; ++t) {
		producers.emplace_back([&, t] {
			for (int i = 0; i < 80; ++i) {
				Present_(frame, 6000 + t, 0x2000);
			}
		});
	}
	for (std::thread& thread : producers) {
		thread.join();
	}
	stop.store(true);
	clearer.join();
	REQUIRE_NOTHROW(frame.LockedPresenterPid());
}

TEST_CASE("Frame channel stats account for drops, filtering, and lock mode", "[unit][ci][present]")
{
	present::FrameChannelHandler frame(0);
	frame.Arbiter().SetPresentBasedLock(true);

	frame.OnDropped(test::FrameConnection(4242),
					ipc::DroppedReport{.messageType = present::kPresentObserved, .count = 17});
	frame.OnDropped(test::FrameConnection(4242),
					ipc::DroppedReport{.messageType = present::kPresentObserved, .count = 3});
	test::ObserveContext(frame, 4242);
	// Failed present: neither locks nor ingests.
	Present_(frame, 7777, 0x1000, present::PresentStatus::Failed);
	// Locks; no present handler yet.
	Present_(frame, 7777, 0x1000);
	std::atomic<int> ingested{0};
	std::atomic<uint32_t> ingestedPid{0};
	frame.SetPresentHandler([&](const pmon::lin::msr::PresentSample& sample) {
		ingestedPid.store(sample.pid);
		ingested.fetch_add(1);
	});
	Present_(frame, 7777, 0x1000);
	Present_(frame, 8888, 0x2000);
	// Failed present after lock-on from the presenter: counted, not ingested.
	Present_(frame, 7777, 0x1000, present::PresentStatus::Failed);
	// Suboptimal still displayed an image, so it is ingested.
	Present_(frame, 7777, 0x1000, present::PresentStatus::Suboptimal);

	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.layerReportedDrops == 20);
	CHECK(stats.dropReports == 2);
	CHECK(stats.contextsObserved == 1);
	CHECK(stats.arbiter.contextActivations == 1);
	CHECK(stats.arbiter.locks == 1);
	CHECK(stats.arbiter.lockMode == present::PresenterLockMode::FirstPresent);
	CHECK(std::string(present::PresenterLockModeToken(stats.arbiter.lockMode)) == "first_present");
	CHECK(stats.presentsReceived == 6);
	CHECK(stats.presentsFiltered == 2);
	CHECK(stats.presentsWithoutHandler == 1);
	CHECK(stats.presentsFailed == 1);
	CHECK(stats.presentsIngested == 2);
	CHECK(ingested.load() == 2);
	CHECK(ingestedPid.load() == 7777);
	REQUIRE(stats.pids.size() == 3);
	CHECK(stats.pids[0].pid == 4242);
	CHECK(stats.pids[0].contexts == 1);
	CHECK(stats.pids[1].pid == 7777);
	CHECK(stats.pids[1].presentsReceived == 5);
	CHECK(stats.pids[1].presentsIngested == 2);
	CHECK(stats.pids[2].pid == 8888);
	CHECK(stats.pids[2].presentsIngested == 0);
}

TEST_CASE("Frame channel context lock is reported as such and keeps every producer", "[unit][ci][present]")
{
	present::FrameChannelHandler frame(0);
	std::atomic<int> ingested{0};
	frame.SetPresentHandler([&](const pmon::lin::msr::PresentSample&) { ingested.fetch_add(1); });
	test::ObserveContext(frame, 4242);
	test::ObserveContext(frame, 5151);
	Present_(frame, 4242, 0x1000);
	Present_(frame, 5151, 0x2000);
	Present_(frame, 4242, 0x1000, present::PresentStatus::Failed);

	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.arbiter.locks == 1);
	CHECK(stats.arbiter.lockMode == present::PresenterLockMode::ContextObserved);
	CHECK(frame.LockedPresenterPid() == 4242);
	CHECK(ingested.load() == 2);
	CHECK(stats.presentsFiltered == 0);
	CHECK(stats.presentsFailed == 1);
}

TEST_CASE("Frame channel end to end: runtime presents reach the handler and report the recorder backlog",
		  "[unit][ci][present][ipc]")
{
	constexpr int kPresents = 30;
	present::FrameChannelHandler frame(20);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(frame);
	reactor.Start();
	std::atomic<int> ingested{0};
	frame.SetPresentHandler([&](const pmon::lin::msr::PresentSample&) { ingested.fetch_add(1); });

	ipc::ClientRuntime client(ipc::ClientConfig{
		.socketSpec = reactor.SocketSpec(),
		.api = ipc::GraphicsApi::Vulkan,
		.build = ipc::LocalBuildIdentity(),
	});
	REQUIRE(client.RawEvents().Emit(present::ContextObserved{.contextId = 1, .handle = 0x10}) == ipc::EmitResult::Sent);
	for (int i = 0; i < kPresents; ++i) {
		const ipc::EmitResult result = client.RawEvents().Emit(present::PresentObserved{
			.surfaceId = 1,
			.serial = (uint64_t)i,
			.startNs = i * 1000,
			.endNs = i * 1000 + 500,
			.swapchainHandle = 0x1000,
		});
		REQUIRE(result == ipc::EmitResult::Sent);
	}

	REQUIRE(WaitFor([&] { return frame.Stats().presentsReceived == kPresents; }));
	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.connections == 1);
	CHECK(stats.contextsObserved == 1);
	CHECK(stats.presentsIngested == kPresents);
	CHECK(stats.testStallMs == 20);
	CHECK(ingested.load() == kPresents);
	CHECK(frame.LockedPresenterPid() == (int)getpid());

	const ipc::RecorderReactorSnapshot snapshot = reactor.Snapshot();
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections[0].channel == ipc::ChannelKind::Frame);
	CHECK(snapshot.connections[0].sequenceGaps == 0);
	CHECK(snapshot.connections[0].maxQueuedBytes > 0);
	reactor.Stop();
}

namespace {
/// Test-only Frame record declared through the registry; no channel handler dispatches message type 0x0F71.
struct DeclaredModuleRecord
{
	/// Payload value.
	uint64_t value = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(value);
	}
};
} // namespace

template <>
struct pmon::lin::ipc::RawEventTraits<DeclaredModuleRecord>
{
	static constexpr ipc::ChannelKind channel = ipc::ChannelKind::Frame;
	static constexpr uint16_t messageType = 0x0F71;
	static constexpr ipc::DeliveryClass delivery = ipc::DeliveryClass::ImmediateLossy;
};

namespace {
const bool kDeclaredModuleRecordRegistered = ipc::RegisterRecordDeclaration<DeclaredModuleRecord>();
} // namespace

TEST_CASE("Frame channel accepts declared module records before binding and rejects undeclared ones",
		  "[unit][ci][present]")
{
	present::FrameChannelHandler frame(0);
	const std::vector<std::byte> declared =
		ipc::EncodePacketToVector(ipc::PacketHeader{.channel = ipc::ChannelKind::Frame, .messageType = 0x0F71},
								  ipc::RawEventHeader{.pid = 4242}, DeclaredModuleRecord{.value = 7});
	ipc::PacketReader reader(declared);
	const ipc::PacketHeader header = reader.Read<ipc::PacketHeader>();
	CHECK(frame.OnPacket(test::FrameConnection(4242), header, reader));
	reader.ExpectEnd();
	CHECK(frame.FrameEvents()->UndeliveredRecords() == 1);

	const std::vector<std::byte> undeclared =
		ipc::EncodePacketToVector(ipc::PacketHeader{.channel = ipc::ChannelKind::Frame, .messageType = 0x0F72},
								  ipc::RawEventHeader{.pid = 4242}, DeclaredModuleRecord{.value = 8});
	ipc::PacketReader undeclaredReader(undeclared);
	const ipc::PacketHeader undeclaredHeader = undeclaredReader.Read<ipc::PacketHeader>();
	CHECK_FALSE(frame.OnPacket(test::FrameConnection(4242), undeclaredHeader, undeclaredReader));
	CHECK(frame.FrameEvents()->UndeliveredRecords() == 1);

	// The stats snapshot reports the same drop, attributed to the declared module record's type.
	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.undeliveredRecords == 1);
	const auto declaredModule =
		std::ranges::find(stats.undeliveredByType, uint16_t{0x0F71}, &ipc::UndeliveredTypeCount::messageType);
	REQUIRE(declaredModule != stats.undeliveredByType.end());
	CHECK(declaredModule->records == 1);
	uint64_t perType = 0;
	for (const ipc::UndeliveredTypeCount& type : stats.undeliveredByType) {
		perType += type.records;
	}
	CHECK(perType == stats.undeliveredRecords);
}

TEST_CASE("Frame channel present samples carry the present serial and expose the frame dispatcher",
		  "[unit][ci][present]")
{
	present::FrameChannelHandler frame(0);
	std::optional<pmon::lin::msr::PresentSample> seen;
	frame.SetPresentHandler([&](const pmon::lin::msr::PresentSample& sample) { seen = sample; });
	CHECK(frame.FrameEvents() != nullptr);

	frame.HandlePresentObserved(test::FrameConnection(4242), present::PresentObserved{
																 .surfaceId = 0x1000,
																 .serial = 9,
																 .startNs = 100,
																 .endNs = 200,
																 .swapchainHandle = 0x1000,
															 });
	REQUIRE(seen.has_value());
	CHECK(seen->pid == 4242);
	CHECK(seen->surfaceId == 0x1000);
	CHECK(seen->serial == 9);
}
