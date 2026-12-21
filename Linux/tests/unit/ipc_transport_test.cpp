// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/ClientRuntime.h>
#include <Ipc/RecorderReactor.h>

#include "unit_test_helpers.h"
#include <Ipc/PacketCodec.h>
#include <Ipc/RawEventPublisher.h>

#include <catch2/catch_test_macros.hpp>

#include "DeferredChecks.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ipc = pmon::lin::ipc;
using ipc::ChannelKind;
using ipc::ClientChannelState;
using ipc::EmitResult;
using ipc::PacketHeader;
using ipc::PacketReader;
using pmon::lin::test::DeferredChecks;

namespace {
/// ImmediateLossy test event on the Frame channel.
struct FrameEvent
{
	uint64_t value = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(value);
	}
};
/// BatchedLossy test event on the Frame channel.
struct BatchedEvent
{
	uint64_t value = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(value);
	}
};
/// BatchedLossy test event on the Work channel (4096-byte datagrams hold a full batch).
struct WorkEvent
{
	uint64_t value = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(value);
	}
};
/// Recorder-to-framework control record on the Overlay channel.
struct ControlRecord
{
	uint32_t pid = 0;
	uint32_t serial = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(pid, serial);
	}
};

constexpr uint16_t kFrameEventType = 0x0F01;
constexpr uint16_t kBatchedEventType = 0x0F02;
constexpr uint16_t kWorkEventType = 0x0F04;
constexpr uint16_t kControlType = 0x0F10;
} // namespace

template <>
struct pmon::lin::ipc::RawEventTraits<FrameEvent>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = kFrameEventType;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};
template <>
struct pmon::lin::ipc::RawEventTraits<BatchedEvent>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = kBatchedEventType;
	static constexpr DeliveryClass delivery = DeliveryClass::BatchedLossy;
};
template <>
struct pmon::lin::ipc::RawEventTraits<WorkEvent>
{
	static constexpr ChannelKind channel = ChannelKind::Work;
	static constexpr uint16_t messageType = kWorkEventType;
	static constexpr DeliveryClass delivery = DeliveryClass::BatchedLossy;
};

namespace {
using unit_test::WaitFor;

/// Records everything one channel handler sees (thread-safe). Frame records decode through a dispatcher; a gate
/// can hold the I/O thread inside OnPacket to fill the client's socket.
class RecordingHandler final : public ipc::IChannelHandler
{
public:
	explicit RecordingHandler(const ChannelKind kind)
		: kind_(kind)
	{
		dispatcher_.Register<FrameEvent>(
			[this](const ipc::ConnectionInfo&, const ipc::RawEventHeader& header, const FrameEvent& event) {
				const std::lock_guard lock(mutex_);
				frameValues.push_back(event.value);
				lastHeader = header;
			});
		dispatcher_.Register<BatchedEvent>(
			[this](const ipc::ConnectionInfo&, const ipc::RawEventHeader&, const BatchedEvent& event) {
				const std::lock_guard lock(mutex_);
				batchedValues.push_back(event.value);
			});
		dispatcher_.Register<WorkEvent>(
			[this](const ipc::ConnectionInfo&, const ipc::RawEventHeader&, const WorkEvent& event) {
				const std::lock_guard lock(mutex_);
				workValues.push_back(event.value);
			});
	}

	[[nodiscard]] ChannelKind Kind() const override { return kind_; }
	void OnConnected(const ipc::ConnectionInfo& connection) override
	{
		{
			const std::lock_guard lock(mutex_);
			connected.push_back(connection);
		}
		if (onConnected) {
			onConnected(connection);
		}
	}
	[[nodiscard]] bool OnPacket(const ipc::ConnectionInfo& connection, const PacketHeader& header,
								PacketReader& reader) override
	{
		{
			std::unique_lock lock(mutex_);
			++packets;
			if (header.flags & ipc::kPacketFlagBatch) {
				++batchPackets;
			}
			gateCv_.wait(lock, [this] { return !gateClosed_; });
		}
		if (onPacket) {
			return onPacket(connection, header, reader);
		}
		return dispatcher_.Dispatch(connection, header, reader);
	}
	void OnDropped(const ipc::ConnectionInfo&, const ipc::DroppedReport& report) override
	{
		const std::lock_guard lock(mutex_);
		droppedReported += report.count;
		droppedType = report.messageType;
	}
	void OnDisconnected(const ipc::ConnectionInfo&) override
	{
		const std::lock_guard lock(mutex_);
		++disconnected;
	}

	/// Holds the next OnPacket calls until OpenGate().
	void CloseGate()
	{
		const std::lock_guard lock(mutex_);
		gateClosed_ = true;
	}
	void OpenGate()
	{
		{
			const std::lock_guard lock(mutex_);
			gateClosed_ = false;
		}
		gateCv_.notify_all();
	}

	/// Runs `read` under the handler lock.
	template <class Read>
	auto Locked(Read read)
	{
		const std::lock_guard lock(mutex_);
		return read();
	}

	/// Custom packet hook (replaces the dispatcher).
	std::function<bool(const ipc::ConnectionInfo&, const PacketHeader&, PacketReader&)> onPacket;
	/// Called after a connection is recorded.
	std::function<void(const ipc::ConnectionInfo&)> onConnected;
	std::vector<ipc::ConnectionInfo> connected;
	std::vector<uint64_t> frameValues;
	std::vector<uint64_t> batchedValues;
	std::vector<uint64_t> workValues;
	ipc::RawEventHeader lastHeader{};
	uint64_t packets = 0;
	uint64_t batchPackets = 0;
	uint64_t droppedReported = 0;
	uint16_t droppedType = 0;
	uint64_t disconnected = 0;
private:
	ChannelKind kind_;
	ipc::RawEventDispatcher dispatcher_;
	std::mutex mutex_;
	std::condition_variable gateCv_;
	bool gateClosed_ = false;
};

/// Collects client events (thread-safe).
struct ClientEvents
{
	std::mutex mutex;
	std::vector<ipc::ClientEvent> events;

	[[nodiscard]] ipc::ClientEventSink Sink()
	{
		return [this](const ipc::ClientEvent& event) {
			const std::lock_guard lock(mutex);
			events.push_back(event);
		};
	}
	[[nodiscard]] std::size_t Count(const ipc::ClientEvent::Kind kind)
	{
		const std::lock_guard lock(mutex);
		return (std::size_t)std::ranges::count(events, kind, &ipc::ClientEvent::kind);
	}
	[[nodiscard]] std::optional<ipc::ClientEvent> First(const ipc::ClientEvent::Kind kind)
	{
		const std::lock_guard lock(mutex);
		const auto it = std::ranges::find(events, kind, &ipc::ClientEvent::kind);
		return it == events.end() ? std::nullopt : std::optional(*it);
	}
};

using unit_test::ClientConfigFor;

/// Flushes until the channel leaves AwaitingWelcome (outbound channels read Welcome on their sends).
[[nodiscard]] ClientChannelState SettleState_(ipc::ClientRuntime& runtime, const ChannelKind channel)
{
	(void)WaitFor([&] {
		runtime.Flush(channel);
		return runtime.State(channel) != ClientChannelState::AwaitingWelcome;
	});
	return runtime.State(channel);
}

[[nodiscard]] const ipc::ClientChannelSnapshot* FindChannel_(const ipc::ClientRuntimeStats& snapshot,
															 const ChannelKind channel)
{
	for (const ipc::ClientChannelSnapshot& entry : snapshot.channels) {
		if (entry.channel == channel) {
			return &entry;
		}
	}
	return nullptr;
}
/// Rejects temporaries: the returned pointer would dangle once the snapshot is destroyed.
[[nodiscard]] const ipc::ClientChannelSnapshot* FindChannel_(ipc::ClientRuntimeStats&&, ChannelKind) = delete;

/// Raw SOCK_SEQPACKET peer for protocol-violation tests (no ClientRuntime policy in the way).
class RawPeer
{
public:
	explicit RawPeer(const std::string& spec)
	{
		fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
		sockaddr_un addr{};
		addr.sun_family = AF_UNIX;
		const std::string name = spec.substr(1);
		std::memcpy(addr.sun_path + 1, name.data(), name.size());
		const auto length = (socklen_t)(offsetof(sockaddr_un, sun_path) + 1 + name.size());
		connected_ = fd_ >= 0 && connect(fd_, reinterpret_cast<const sockaddr*>(&addr), length) == 0;
	}
	~RawPeer()
	{
		if (fd_ >= 0) {
			close(fd_);
		}
	}
	RawPeer(const RawPeer&) = delete;
	RawPeer& operator=(const RawPeer&) = delete;

	[[nodiscard]] bool Connected() const { return connected_; }
	bool Send(const std::vector<std::byte>& bytes) const
	{
		return send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL) == (ssize_t)bytes.size();
	}
	/// Sends a valid Hello for `channel` (optionally with another protocol version, build, or claimed pid).
	bool SendHello(const ChannelKind channel, const uint32_t protocolVersion = ipc::kProtocolVersion,
				   const ipc::BuildIdentity& build = ipc::LocalBuildIdentity(),
				   const uint32_t pid = (uint32_t)getpid()) const
	{
		const ipc::Hello hello{.channel = channel,
							   .api = ipc::GraphicsApi::Vulkan,
							   .pid = pid,
							   .forkGeneration = 0,
							   .frameworkInstanceId = 1,
							   .build = build};
		return Send(ipc::EncodePacketToVector(PacketHeader{.protocolVersion = protocolVersion,
														   .channel = ChannelKind::Connection,
														   .messageType = (uint16_t)ipc::TransportMessage::Hello,
														   .sequence = 0},
											  hello));
	}
	/// Next datagram (empty on EOF or timeout).
	[[nodiscard]] std::vector<std::byte> Receive(const int timeoutMs = 2000) const
	{
		pollfd entry{.fd = fd_, .events = POLLIN, .revents = 0};
		if (poll(&entry, 1, timeoutMs) <= 0) {
			return {};
		}
		std::vector<std::byte> bytes(65536);
		const ssize_t n = recv(fd_, bytes.data(), bytes.size(), 0);
		bytes.resize(n > 0 ? (std::size_t)n : 0);
		return bytes;
	}
	/// Reads the Welcome answer.
	[[nodiscard]] std::optional<ipc::Welcome> ReceiveWelcome() const
	{
		const std::vector<std::byte> bytes = Receive();
		if (bytes.empty()) {
			return std::nullopt;
		}
		PacketReader reader(bytes);
		(void)reader.Read<PacketHeader>();
		return reader.Read<ipc::Welcome>();
	}
	/// True once the recorder closed the connection.
	[[nodiscard]] bool WaitClosed() const
	{
		for (int i = 0; i < 4; ++i) {
			pollfd entry{.fd = fd_, .events = POLLIN, .revents = 0};
			if (poll(&entry, 1, 2000) <= 0) {
				return false;
			}
			std::array<std::byte, 4096> sink{};
			if (recv(fd_, sink.data(), sink.size(), MSG_DONTWAIT) <= 0) {
				return true;
			}
		}
		return false;
	}
private:
	int fd_ = -1;
	bool connected_ = false;
};

/// Started reactor with a recording Frame handler.
struct FrameRecorder
{
	explicit FrameRecorder(ipc::RecorderReactorOptions options = {})
		: reactor(std::move(options))
	{
		reactor.AddHandler(frame);
		reactor.Start();
	}
	RecordingHandler frame{ChannelKind::Frame};
	ipc::RecorderReactor reactor;
};

[[nodiscard]] PacketHeader FrameHeader_(const uint16_t messageType, const uint64_t sequence)
{
	return PacketHeader{.channel = ChannelKind::Frame, .messageType = messageType, .sequence = sequence};
}
} // namespace

TEST_CASE("ipc transport: handshake, routing, and raw-event delivery", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	ClientEvents events;
	ipc::ClientRuntime client(ClientConfigFor(recorder.reactor), events.Sink());
	REQUIRE(client.Configured());
	CHECK(client.State(ChannelKind::Frame) == ClientChannelState::Idle);

	CHECK(client.RawEvents().Emit(FrameEvent{.value = 1}) == EmitResult::Sent);
	CHECK(SettleState_(client, ChannelKind::Frame) == ClientChannelState::Active);
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 2}) == EmitResult::Sent);
	REQUIRE(WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.frameValues.size() == 2; }); }));

	recorder.frame.Locked([&] {
		CHECK(recorder.frame.frameValues == std::vector<uint64_t>{1, 2});
		REQUIRE(recorder.frame.connected.size() == 1);
		CHECK(recorder.frame.connected[0].pid == (uint32_t)getpid());
		CHECK(recorder.frame.connected[0].peerPid == (uint32_t)getpid());
		CHECK(recorder.frame.connected[0].api == ipc::GraphicsApi::Vulkan);
		CHECK(recorder.frame.connected[0].frameworkInstanceId == client.InstanceId());
		CHECK(recorder.frame.lastHeader.pid == (uint32_t)getpid());
		CHECK(recorder.frame.lastHeader.frameworkInstanceId == client.InstanceId());
		CHECK(recorder.frame.lastHeader.graphicsApi == (uint8_t)ipc::GraphicsApi::Vulkan);
		CHECK(recorder.frame.lastHeader.producerSequence > 0);
	});
	CHECK(events.Count(ipc::ClientEvent::Kind::Connected) == 1);
	CHECK(events.Count(ipc::ClientEvent::Kind::Welcomed) == 1);

	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	CHECK(snapshot.running);
	CHECK(snapshot.accepted == 1);
	CHECK(snapshot.openConnections == 1);
	CHECK(snapshot.protocolErrors == 0);
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections[0].state == ipc::RecorderConnectionState::Active);
	CHECK(snapshot.connections[0].channel == ChannelKind::Frame);
	CHECK(snapshot.connections[0].packetsReceived == 3);
	CHECK(snapshot.connections[0].sequenceGaps == 0);

	const ipc::ClientRuntimeStats framework = client.Stats();
	const ipc::ClientChannelSnapshot* frame = FindChannel_(framework, ChannelKind::Frame);
	REQUIRE(frame != nullptr);
	CHECK(frame->state == ClientChannelState::Active);
	CHECK(frame->sent == 3);
	CHECK(frame->dropped == 0);
	CHECK(frame->connectionId == snapshot.connections[0].connectionId);
	CHECK(client.RawEvents().Counters().accepted == 2);

	// An exec'd child must not inherit the listener or either end of the connection.
	int sockets = 0;
	for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
		std::error_code ec;
		const std::filesystem::path target = std::filesystem::read_symlink(entry.path(), ec);
		if (ec || !target.string().starts_with("socket:")) {
			continue;
		}
		++sockets;
		const int fd = std::stoi(entry.path().filename().string());
		INFO("fd " << fd);
		CHECK((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0);
	}
	CHECK(sockets >= 3);
}

TEST_CASE("ipc transport: an unconfigured client never connects", "[unit][ci][ipc]")
{
	ipc::ClientRuntime client(ipc::ClientConfig{});
	CHECK_FALSE(client.Configured());
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 1}) == EmitResult::Unavailable);
	CHECK(client.State(ChannelKind::Frame) == ClientChannelState::Disabled);
	CHECK(client.RawEvents().Counters().unavailable == 1);
}

TEST_CASE("ipc transport: a missing listener fails once per fork generation", "[unit][ci][ipc]")
{
	ClientEvents events;
	ipc::ClientRuntime client(ipc::ClientConfig{.socketSpec = "@pmon/unit-test-no-listener/0"}, events.Sink());
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 1}) == EmitResult::Unavailable);
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 2}) == EmitResult::Unavailable);
	CHECK(client.State(ChannelKind::Frame) == ClientChannelState::ConnectFailed);
	CHECK(events.Count(ipc::ClientEvent::Kind::ConnectFailed) == 1);
	const ipc::ClientRuntimeStats stats = client.Stats();
	const ipc::ClientChannelSnapshot* frame = FindChannel_(stats, ChannelKind::Frame);
	REQUIRE(frame != nullptr);
	CHECK(frame->connectAttempts == 1);
}

TEST_CASE("ipc transport: build mismatch is rejected with one Welcome", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	ClientEvents events;
	ipc::ClientConfig config = ClientConfigFor(recorder.reactor);
	config.build = ipc::LocalBuildIdentity("unit-mismatch");
	ipc::ClientRuntime client(config, events.Sink());

	(void)client.RawEvents().Emit(FrameEvent{.value = 1});
	CHECK(SettleState_(client, ChannelKind::Frame) == ClientChannelState::Rejected);
	const std::optional<ipc::ClientEvent> rejected = events.First(ipc::ClientEvent::Kind::Rejected);
	REQUIRE(rejected.has_value());
	CHECK(rejected->welcome == ipc::WelcomeStatus::BuildMismatch);
	CHECK(rejected->detail == ipc::LocalBuildIdentity().label.Str());
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 2}) == EmitResult::Unavailable);
	CHECK(events.Count(ipc::ClientEvent::Kind::Rejected) == 1);

	REQUIRE(WaitFor([&] { return recorder.reactor.Snapshot().openConnections == 0; }));
	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	CHECK(snapshot.rejectedBuild == 1);
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections[0].state == ipc::RecorderConnectionState::Rejected);
	CHECK(snapshot.connections[0].welcome == ipc::WelcomeStatus::BuildMismatch);
	CHECK(snapshot.connections[0].peerBuild == config.build.label.Str());
	recorder.frame.Locked([&] {
		CHECK(recorder.frame.connected.empty());
		CHECK(recorder.frame.frameValues.empty());
	});
}

TEST_CASE("ipc transport: late packets fill sequence holes instead of counting as gaps", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	RawPeer peer(recorder.reactor.SocketSpec());
	REQUIRE(peer.SendHello(ChannelKind::Frame));
	REQUIRE(peer.ReceiveWelcome().has_value());
	// 1, 3, 2 (two senders racing), then 5 (4 really lost).
	for (const uint64_t sequence : {1, 3, 2, 5}) {
		REQUIRE(peer.Send(ipc::EncodePacketToVector(FrameHeader_(kFrameEventType, sequence), ipc::RawEventHeader{},
													FrameEvent{.value = sequence})));
	}
	REQUIRE(WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.frameValues.size() == 4; }); }));
	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections[0].sequenceReordered == 1);
	CHECK(snapshot.connections[0].sequenceGaps == 1);
	CHECK(snapshot.frame.sequenceGaps == 1);
}

TEST_CASE("ipc transport: channel totals survive closed-history eviction", "[unit][ci][ipc]")
{
	FrameRecorder recorder(ipc::RecorderReactorOptions{.closedHistory = 1});
	for (uint64_t i = 0; i < 3; ++i) {
		{
			RawPeer peer(recorder.reactor.SocketSpec());
			REQUIRE(peer.SendHello(ChannelKind::Frame));
			REQUIRE(peer.ReceiveWelcome().has_value());
			REQUIRE(peer.Send(ipc::EncodePacketToVector(FrameHeader_(kFrameEventType, 2), ipc::RawEventHeader{},
														FrameEvent{.value = i})));
			REQUIRE(WaitFor([&] {
				return recorder.frame.Locked([&] { return recorder.frame.frameValues.size() == (std::size_t)i + 1; });
			}));
		}
		REQUIRE(WaitFor([&] { return recorder.reactor.Snapshot().openConnections == 0; }));
	}

	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections.front().sequenceGaps == 1);
	CHECK(snapshot.frame.sequenceGaps == 3);
}

TEST_CASE("ipc transport: the connection pid comes from the peer credential, not Hello", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	RawPeer peer(recorder.reactor.SocketSpec());
	REQUIRE(peer.SendHello(ChannelKind::Frame, ipc::kProtocolVersion, ipc::LocalBuildIdentity(), 424242));
	REQUIRE(peer.ReceiveWelcome().has_value());
	REQUIRE(WaitFor([&] { return recorder.frame.Locked([&] { return !recorder.frame.connected.empty(); }); }));
	recorder.frame.Locked([&] {
		REQUIRE(recorder.frame.connected.size() == 1);
		CHECK(recorder.frame.connected[0].pid == (uint32_t)getpid());
		CHECK(recorder.frame.connected[0].helloPid == 424242);
	});
	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections[0].pid == (uint32_t)getpid());
	CHECK(snapshot.connections[0].helloPid == 424242);
}

TEST_CASE("ipc transport: protocol violations close the connection and are counted", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	const std::string spec = recorder.reactor.SocketSpec();

	SECTION("protocol version mismatch")
	{
		RawPeer peer(spec);
		REQUIRE(peer.Connected());
		REQUIRE(peer.SendHello(ChannelKind::Frame, ipc::kProtocolVersion + 1));
		const std::optional<ipc::Welcome> welcome = peer.ReceiveWelcome();
		REQUIRE(welcome.has_value());
		CHECK(welcome->status == ipc::WelcomeStatus::ProtocolMismatch);
		CHECK(peer.WaitClosed());
		CHECK(recorder.reactor.Snapshot().rejectedProtocol == 1);
	}
	SECTION("unknown channel kind")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Trace));
		const std::optional<ipc::Welcome> welcome = peer.ReceiveWelcome();
		REQUIRE(welcome.has_value());
		CHECK(welcome->status == ipc::WelcomeStatus::UnknownChannel);
		CHECK(peer.WaitClosed());
		CHECK(recorder.reactor.Snapshot().rejectedChannel == 1);
	}
	SECTION("first record is not Hello")
	{
		RawPeer peer(spec);
		REQUIRE(peer.Send(ipc::EncodePacketToVector(FrameHeader_(kFrameEventType, 0), ipc::RawEventHeader{},
													FrameEvent{.value = 1})));
		CHECK(peer.WaitClosed());
		const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
		CHECK(snapshot.protocolErrors == 1);
		CHECK(snapshot.connections.at(0).closeReason == "first record was not Hello");
	}
	SECTION("unknown message type")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Frame));
		REQUIRE(peer.ReceiveWelcome().has_value());
		REQUIRE(peer.Send(
			ipc::EncodePacketToVector(FrameHeader_(0x0FFF, 1), ipc::RawEventHeader{}, FrameEvent{.value = 1})));
		CHECK(peer.WaitClosed());
		const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
		CHECK(snapshot.unknownMessages == 1);
		CHECK(snapshot.protocolErrors == 1);
		CHECK(WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.disconnected == 1; }); }));
	}
	SECTION("unknown transport message")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Frame));
		REQUIRE(peer.ReceiveWelcome().has_value());
		REQUIRE(peer.Send(ipc::EncodePacketToVector(
			PacketHeader{.channel = ChannelKind::Connection, .messageType = 0x0009, .sequence = 1})));
		CHECK(peer.WaitClosed());
		CHECK(recorder.reactor.Snapshot().unknownMessages == 1);
	}
	SECTION("malformed payload")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Frame));
		REQUIRE(peer.ReceiveWelcome().has_value());
		REQUIRE(peer.Send(ipc::EncodePacketToVector(FrameHeader_(kFrameEventType, 1), ipc::RawEventHeader{})));
		CHECK(peer.WaitClosed());
		CHECK(recorder.reactor.Snapshot().malformed == 1);
	}
	SECTION("trailing data")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Frame));
		REQUIRE(peer.ReceiveWelcome().has_value());
		REQUIRE(peer.Send(ipc::EncodePacketToVector(FrameHeader_(kFrameEventType, 1), ipc::RawEventHeader{},
													FrameEvent{.value = 1}, uint32_t{0xdeadbeef})));
		CHECK(peer.WaitClosed());
		const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
		CHECK(snapshot.malformed == 1);
		recorder.frame.Locked([&] { CHECK(recorder.frame.frameValues == std::vector<uint64_t>{1}); });
	}
	SECTION("oversized datagram")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Frame));
		REQUIRE(peer.ReceiveWelcome().has_value());
		REQUIRE(peer.Send(std::vector<std::byte>(ipc::MaxDatagramBytes(ChannelKind::Frame) + 1)));
		CHECK(peer.WaitClosed());
		CHECK(recorder.reactor.Snapshot().oversized == 1);
	}
	SECTION("record for another channel")
	{
		RawPeer peer(spec);
		REQUIRE(peer.SendHello(ChannelKind::Frame));
		REQUIRE(peer.ReceiveWelcome().has_value());
		REQUIRE(peer.Send(ipc::EncodePacketToVector(
			PacketHeader{.channel = ChannelKind::Overlay, .messageType = kControlType, .sequence = 1})));
		CHECK(peer.WaitClosed());
		const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
		CHECK(snapshot.protocolErrors == 1);
		CHECK(snapshot.malformed == 0);
	}
	SECTION("bad magic")
	{
		RawPeer peer(spec);
		REQUIRE(peer.Send(ipc::EncodePacketToVector(PacketHeader{.magic = 0x1234})));
		CHECK(peer.WaitClosed());
		CHECK(recorder.reactor.Snapshot().malformed == 1);
	}
}

TEST_CASE("ipc transport: peers with another uid are refused", "[unit][ci][ipc]")
{
	FrameRecorder recorder(ipc::RecorderReactorOptions{.allowedUid = (uint32_t)getuid() + 1});
	RawPeer peer(recorder.reactor.SocketSpec());
	REQUIRE(peer.Connected());
	CHECK(peer.WaitClosed());
	CHECK(recorder.reactor.Snapshot().peerRejected == 1);
	CHECK(recorder.reactor.Snapshot().accepted == 0);
}

TEST_CASE("ipc transport: batched events share one datagram", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	ipc::ClientRuntime client(ClientConfigFor(recorder.reactor));
	for (uint64_t i = 1; i <= 3; ++i) {
		CHECK(client.RawEvents().Emit(BatchedEvent{.value = i}) == EmitResult::Batched);
	}
	client.RawEvents().FlushBatch();
	REQUIRE(WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.batchedValues.size() == 3; }); }));
	recorder.frame.Locked([&] {
		CHECK(recorder.frame.batchedValues == std::vector<uint64_t>{1, 2, 3});
		CHECK(recorder.frame.batchPackets == 1);
	});

	// The channel's datagram limit closes a batch early (Frame's 512 bytes hold only a few records); the event
	// that did not fit opens the next batch.
	for (uint64_t i = 0; i < 30; ++i) {
		CHECK(client.RawEvents().Emit(BatchedEvent{.value = 100 + i}) == EmitResult::Batched);
	}
	// An immediate event on the same channel sends the open batch first, so arrival order is preserved.
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 5}) == EmitResult::Sent);
	REQUIRE(WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.frameValues.size() == 1; }); }));
	recorder.frame.Locked([&] {
		REQUIRE(recorder.frame.batchedValues.size() == 33);
		for (uint64_t i = 0; i < 30; ++i) {
			CHECK(recorder.frame.batchedValues[3 + i] == 100 + i);
		}
		CHECK(recorder.frame.batchPackets >= 4);
		CHECK(recorder.frame.frameValues == std::vector<uint64_t>{5});
	});
}

TEST_CASE("ipc transport: a batch is sent once it holds kMaxBatchRecords events", "[unit][ci][ipc]")
{
	RecordingHandler work(ChannelKind::Work);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(work);
	reactor.Start();
	ipc::ClientRuntime client(ClientConfigFor(reactor));
	for (uint64_t i = 0; i < ipc::detail::kMaxBatchRecords - 1; ++i) {
		CHECK(client.RawEvents().Emit(WorkEvent{.value = i}) == EmitResult::Batched);
	}
	CHECK(client.RawEvents().Emit(WorkEvent{.value = 999}) == EmitResult::Sent);
	CHECK(client.RawEvents().Emit(WorkEvent{.value = 1000}) == EmitResult::Batched);
	REQUIRE(
		WaitFor([&] { return work.Locked([&] { return work.workValues.size() == ipc::detail::kMaxBatchRecords; }); }));
	client.RawEvents().FlushBatch();
	REQUIRE(WaitFor(
		[&] { return work.Locked([&] { return work.workValues.size() == ipc::detail::kMaxBatchRecords + 1; }); }));
	work.Locked([&] {
		CHECK(work.batchPackets == 2);
		CHECK(work.workValues[ipc::detail::kMaxBatchRecords - 1] == 999);
		CHECK(work.workValues.back() == 1000);
	});
}

TEST_CASE("ipc transport: backpressure drops and reports loss", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	ClientEvents events;
	ipc::ClientRuntime client(ClientConfigFor(recorder.reactor), events.Sink());
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 0}) == EmitResult::Sent);
	REQUIRE(SettleState_(client, ChannelKind::Frame) == ClientChannelState::Active);

	// Hold the recorder I/O thread so the client's socket fills up.
	recorder.frame.CloseGate();
	uint64_t sent = 1;
	uint64_t dropped = 0;
	for (uint64_t i = 1; i < 200000 && dropped < 25; ++i) {
		const EmitResult result = client.RawEvents().Emit(FrameEvent{.value = i});
		REQUIRE((result == EmitResult::Sent || result == EmitResult::Dropped));
		if (result == EmitResult::Sent) {
			REQUIRE(dropped == 0);
			++sent;
		} else {
			++dropped;
		}
	}
	REQUIRE(dropped == 25);
	CHECK(events.Count(ipc::ClientEvent::Kind::DropsStarted) == 1);
	const ipc::ClientRuntimeStats fullStats = client.Stats();
	const ipc::ClientChannelSnapshot* full = FindChannel_(fullStats, ChannelKind::Frame);
	REQUIRE(full != nullptr);
	CHECK(full->dropped == dropped);
	CHECK(full->pendingDrops == dropped);

	recorder.frame.OpenGate();
	REQUIRE(WaitFor([&] {
		client.Flush(ChannelKind::Frame);
		const ipc::ClientRuntimeStats stats = client.Stats();
		const ipc::ClientChannelSnapshot* frame = FindChannel_(stats, ChannelKind::Frame);
		return frame != nullptr && frame->pendingDrops == 0 && recorder.frame.Locked([&] {
			return recorder.frame.frameValues.size() == sent && recorder.frame.droppedReported == dropped;
		});
	}));
	recorder.frame.Locked([&] {
		CHECK(recorder.frame.frameValues.size() == sent);
		CHECK(recorder.frame.droppedReported == dropped);
		CHECK(recorder.frame.droppedType == kFrameEventType);
	});
	CHECK(events.Count(ipc::ClientEvent::Kind::DropsReported) >= 1);

	// Drop reports are unsequenced, so the recorder sees the trailing loss as gaps once the next record arrives.
	CHECK(recorder.reactor.Snapshot().connections[0].sequenceGaps == 0);
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 200000}) == EmitResult::Sent);
	REQUIRE(
		WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.frameValues.size() == sent + 1; }); }));

	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	REQUIRE(snapshot.connections.size() == 1);
	CHECK(snapshot.connections[0].droppedReported == dropped);
	CHECK(snapshot.connections[0].sequenceGaps == dropped);
	CHECK(snapshot.connections[0].maxQueuedBytes > 0);

	const ipc::ClientRuntimeStats drainedStats = client.Stats();
	const ipc::ClientChannelSnapshot* drained = FindChannel_(drainedStats, ChannelKind::Frame);
	REQUIRE(drained != nullptr);
	CHECK(drained->dropsReported == dropped);
	const ipc::RawEventCounters counters = client.RawEvents().Counters();
	CHECK(counters.dropped == dropped);
	CHECK(counters.emitted == sent + 1 + dropped);
}

TEST_CASE("ipc transport: recorder records reach injected framework handlers on duplex channels", "[unit][ci][ipc]")
{
	RecordingHandler overlay(ChannelKind::Overlay);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(overlay);
	std::atomic<uint32_t> serial{0};
	overlay.onConnected = [&](const ipc::ConnectionInfo& connection) {
		(void)reactor.PostQueued(connection.connectionId,
								 ipc::MakePacketEncoder(ChannelKind::Overlay, kControlType,
														ControlRecord{.pid = connection.pid, .serial = ++serial}));
	};
	reactor.Start();

	std::mutex inboxMutex;
	std::vector<ControlRecord> inbox;
	// Declared before client so the IO thread that records into it is gone before it is destroyed.
	DeferredChecks handlerChecks;
	ipc::ClientRuntime client(ClientConfigFor(reactor));
	client.SetRecordHandler(ChannelKind::Overlay, kControlType, [&](const PacketHeader& header, PacketReader& reader) {
		PMON_DEFERRED_CHECK(handlerChecks, header.channel == ChannelKind::Overlay);
		ControlRecord control = reader.Read<ControlRecord>();
		reader.ExpectEnd();
		const std::lock_guard lock(inboxMutex);
		inbox.push_back(control);
	});
	client.Connect(ChannelKind::Overlay);

	REQUIRE(WaitFor([&] {
		const std::lock_guard lock(inboxMutex);
		return !inbox.empty();
	}));
	handlerChecks.Replay();
	{
		const std::lock_guard lock(inboxMutex);
		REQUIRE(inbox.size() == 1);
		CHECK(inbox[0].pid == (uint32_t)getpid());
		CHECK(inbox[0].serial == 1);
	}
	CHECK(client.State(ChannelKind::Overlay) == ClientChannelState::Active);

	const ipc::ClientRuntimeStats snapshot = client.Stats();
	CHECK(snapshot.ioThread == ipc::IoThreadState::Running);
	REQUIRE(snapshot.handlers.size() == 1);
	CHECK(snapshot.handlers[0].handled == 1);
	CHECK(snapshot.handlers[0].rejected == 0);

	// Unknown recorder record types are discarded and counted, not fatal.
	const uint64_t connectionId = overlay.Locked([&] { return overlay.connected.at(0).connectionId; });
	(void)reactor.PostQueued(connectionId, ipc::MakePacketEncoder(ChannelKind::Overlay, 0x0F11, ControlRecord{}));
	REQUIRE(WaitFor([&] {
		const ipc::ClientRuntimeStats stats = client.Stats();
		const ipc::ClientChannelSnapshot* channel = FindChannel_(stats, ChannelKind::Overlay);
		return channel != nullptr && channel->receiveRejected == 1;
	}));
	CHECK(client.State(ChannelKind::Overlay) == ClientChannelState::Active);
}

TEST_CASE("ipc transport: handlers run in arrival order without present-driven calls", "[unit][ci][ipc]")
{
	RecordingHandler overlay(ChannelKind::Overlay);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(overlay);
	reactor.Start();

	std::mutex orderMutex;
	std::vector<uint32_t> order;
	ipc::ClientRuntime client(ClientConfigFor(reactor));
	client.SetRecordHandler(ChannelKind::Overlay, kControlType, [&](const PacketHeader&, PacketReader& reader) {
		const ControlRecord control = reader.Read<ControlRecord>();
		reader.ExpectEnd();
		const std::lock_guard lock(orderMutex);
		order.push_back(control.serial);
	});
	client.Connect(ChannelKind::Overlay);
	REQUIRE(WaitFor([&] { return overlay.Locked([&] { return !overlay.connected.empty(); }); }));
	const uint64_t connectionId = overlay.Locked([&] { return overlay.connected[0].connectionId; });
	for (uint32_t i = 1; i <= 5; ++i) {
		REQUIRE(reactor.PostQueued(connectionId, ipc::MakePacketEncoder(ChannelKind::Overlay, kControlType,
																		ControlRecord{.pid = 0, .serial = i})));
	}
	REQUIRE(WaitFor([&] {
		const std::lock_guard lock(orderMutex);
		return order.size() == 5;
	}));
	CHECK(order == std::vector<uint32_t>{1, 2, 3, 4, 5});
	CHECK(client.Stats().handlers[0].handled == 5);
}

TEST_CASE("ipc transport: Overlay datagram limit is 4096 and larger is rejected", "[unit][ci][ipc]")
{
	CHECK(ipc::MaxDatagramBytes(ChannelKind::Overlay) == 4096);

	RecordingHandler overlay(ChannelKind::Overlay);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(overlay);
	reactor.Start();

	std::atomic<uint64_t> handled{0};
	ipc::ClientRuntime client(ClientConfigFor(reactor));
	client.SetRecordHandler(ChannelKind::Overlay, kControlType, [&](const PacketHeader&, PacketReader& reader) {
		(void)reader.Read<ControlRecord>();
		reader.ExpectEnd();
		handled.fetch_add(1, std::memory_order_relaxed);
	});
	client.Connect(ChannelKind::Overlay);
	REQUIRE(WaitFor([&] { return overlay.Locked([&] { return !overlay.connected.empty(); }); }));
	const uint64_t connectionId = overlay.Locked([&] { return overlay.connected[0].connectionId; });

	REQUIRE(
		reactor.PostQueued(connectionId, ipc::MakePacketEncoder(ChannelKind::Overlay, kControlType, ControlRecord{})));
	REQUIRE(WaitFor([&] { return handled.load(std::memory_order_relaxed) == 1; }));

	// A recorder encoder that exceeds the channel limit is accepted into the queue then dropped by Pump.
	REQUIRE(reactor.PostQueued(connectionId, [](const uint64_t sequence) {
		std::vector<std::byte> bytes(4097, std::byte{0});
		PacketHeader header{.channel = ChannelKind::Overlay, .messageType = kControlType, .sequence = sequence};
		std::memcpy(bytes.data(), &header, sizeof(header));
		return bytes;
	}));
	REQUIRE(WaitFor([&] { return reactor.Snapshot().connections.at(0).sendsDropped == 1; }));
	CHECK(handled.load(std::memory_order_relaxed) == 1);
}

TEST_CASE("ipc transport: queued recorder sends are bounded", "[unit][ci][ipc]")
{
	RecordingHandler overlay(ChannelKind::Overlay);
	ipc::RecorderReactor reactor(ipc::RecorderReactorOptions{.maxQueuedSends = 0});
	reactor.AddHandler(overlay);
	reactor.Start();
	ipc::ClientRuntime client(ClientConfigFor(reactor));
	client.SetRecordHandler(ChannelKind::Overlay, kControlType, [](const PacketHeader&, PacketReader& reader) {
		(void)reader.Read<ControlRecord>();
		reader.ExpectEnd();
	});
	client.Connect(ChannelKind::Overlay);
	REQUIRE(WaitFor([&] { return overlay.Locked([&] { return !overlay.connected.empty(); }); }));
	const uint64_t connectionId = overlay.Locked([&] { return overlay.connected[0].connectionId; });
	CHECK_FALSE(
		reactor.PostQueued(connectionId, ipc::MakePacketEncoder(ChannelKind::Overlay, kControlType, ControlRecord{})));
	CHECK_FALSE(reactor.PostQueued(connectionId + 100,
								   ipc::MakePacketEncoder(ChannelKind::Overlay, kControlType, ControlRecord{})));
	CHECK(reactor.Snapshot().connections.at(0).sendsDropped == 1);
}

TEST_CASE("ipc transport: a forked child reconnects with its own identity", "[unit][ci][ipc]")
{
	RecordingHandler overlay(ChannelKind::Overlay);
	RecordingHandler frame(ChannelKind::Frame);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(frame);
	reactor.AddHandler(overlay);
	overlay.onConnected = [&](const ipc::ConnectionInfo& connection) {
		(void)reactor.PostQueued(connection.connectionId,
								 ipc::MakePacketEncoder(ChannelKind::Overlay, kControlType,
														ControlRecord{.pid = connection.pid, .serial = 0}));
	};
	reactor.Start();

	ClientEvents events;
	std::mutex inboxMutex;
	std::vector<ControlRecord> inbox;
	ipc::ClientRuntime client(ClientConfigFor(reactor), events.Sink());
	client.SetRecordHandler(ChannelKind::Overlay, kControlType, [&](const PacketHeader&, PacketReader& reader) {
		ControlRecord control = reader.Read<ControlRecord>();
		reader.ExpectEnd();
		const std::lock_guard lock(inboxMutex);
		inbox.push_back(control);
	});
	client.Connect(ChannelKind::Overlay);
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 1}) == EmitResult::Sent);
	REQUIRE(SettleState_(client, ChannelKind::Frame) == ClientChannelState::Active);
	REQUIRE(WaitFor([&] {
		const std::lock_guard lock(inboxMutex);
		return !inbox.empty();
	}));
	const uint64_t parentInstance = client.InstanceId();

	const pid_t child = fork();
	REQUIRE(child >= 0);
	if (child == 0) {
		// Child: the inherited connections must not be used; new ones carry the child pid.
		int code = 0;
		if (client.State(ChannelKind::Frame) != ClientChannelState::Idle) {
			code = 10;
		} else if (client.RawEvents().Emit(FrameEvent{.value = 2}) != EmitResult::Sent) {
			code = 11;
		} else if (client.InstanceId() == parentInstance) {
			code = 12;
		} else {
			{
				const std::lock_guard lock(inboxMutex);
				inbox.clear();
			}
			client.Connect(ChannelKind::Overlay);
			bool gotOwn = false;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			while (!gotOwn && std::chrono::steady_clock::now() < deadline) {
				{
					const std::lock_guard lock(inboxMutex);
					for (const ControlRecord& control : inbox) {
						if (control.pid == (uint32_t)getpid()) {
							gotOwn = true;
							break;
						}
					}
				}
				if (gotOwn) {
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			code = gotOwn ? 0 : 14;
			if (code == 0 && events.Count(ipc::ClientEvent::Kind::ForkReset) < 2) {
				code = 15;
			}
		}
		_exit(code);
	}
	int status = 0;
	REQUIRE(waitpid(child, &status, 0) == child);
	REQUIRE(WIFEXITED(status));
	CHECK(WEXITSTATUS(status) == 0);

	REQUIRE(WaitFor([&] { return frame.Locked([&] { return frame.frameValues.size() == 2; }); }));
	frame.Locked([&] {
		REQUIRE(frame.connected.size() == 2);
		CHECK(frame.connected[0].pid == (uint32_t)getpid());
		CHECK(frame.connected[1].pid == (uint32_t)child);
		CHECK(frame.connected[1].peerPid == (uint32_t)child);
		CHECK(frame.connected[1].forkGeneration == frame.connected[0].forkGeneration + 1);
		CHECK(frame.connected[1].frameworkInstanceId != frame.connected[0].frameworkInstanceId);
	});
	overlay.Locked([&] { CHECK(overlay.connected.size() == 2); });

	// The parent's own connections are untouched by the child.
	CHECK(client.State(ChannelKind::Frame) == ClientChannelState::Active);
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 3}) == EmitResult::Sent);
	CHECK(client.InstanceId() == parentInstance);
	REQUIRE(WaitFor([&] { return frame.Locked([&] { return frame.frameValues.size() == 3; }); }));

	// The child's first record is stamped after its fork reset, so it directly follows the child's Hello.
	const ipc::RecorderReactorSnapshot snapshot = reactor.Snapshot();
	const auto childFrame = std::ranges::find_if(snapshot.connections, [&](const ipc::RecorderConnectionSnapshot& c) {
		return c.pid == (uint32_t)child && c.channel == ChannelKind::Frame;
	});
	REQUIRE(childFrame != snapshot.connections.end());
	CHECK(childFrame->sequenceGaps == 0);
	CHECK(childFrame->sequenceReordered == 0);
}

TEST_CASE("ipc transport: a forked child that never uses IPC does not hold the parent's connection", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	std::optional<ipc::ClientRuntime> client;
	client.emplace(ClientConfigFor(recorder.reactor));
	CHECK(client->RawEvents().Emit(FrameEvent{.value = 1}) == EmitResult::Sent);
	REQUIRE(SettleState_(*client, ChannelKind::Frame) == ClientChannelState::Active);

	// The child only waits, so the parent's close is the only thing that can end the connection.
	int toChild[2] = {-1, -1};
	REQUIRE(pipe(toChild) == 0);
	const pid_t child = fork();
	REQUIRE(child >= 0);
	if (child == 0) {
		(void)close(toChild[1]);
		char byte = 0;
		(void)read(toChild[0], &byte, 1);
		_exit(0);
	}
	(void)close(toChild[0]);

	client.reset();
	const bool closed = WaitFor([&] { return recorder.reactor.Snapshot().openConnections == 0; });
	(void)close(toChild[1]);
	int status = 0;
	REQUIRE(waitpid(child, &status, 0) == child);
	CHECK(closed);
}

TEST_CASE("ipc transport: Stop closes connections in flight", "[unit][ci][ipc]")
{
	FrameRecorder recorder;
	ClientEvents events;
	ipc::ClientRuntime client(ClientConfigFor(recorder.reactor), events.Sink());
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 1}) == EmitResult::Sent);
	REQUIRE(SettleState_(client, ChannelKind::Frame) == ClientChannelState::Active);
	REQUIRE(WaitFor([&] { return recorder.frame.Locked([&] { return recorder.frame.connected.size() == 1; }); }));

	const auto start = std::chrono::steady_clock::now();
	recorder.reactor.Stop();
	CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
	CHECK_FALSE(recorder.reactor.Running());
	recorder.frame.Locked([&] { CHECK(recorder.frame.disconnected == 1); });
	const ipc::RecorderReactorSnapshot snapshot = recorder.reactor.Snapshot();
	CHECK(snapshot.openConnections == 0);
	CHECK(snapshot.connections.at(0).closeReason == "reactor stopped");
	recorder.reactor.Stop();

	// The next sends notice the peer is gone and stop for this fork generation.
	REQUIRE(WaitFor([&] {
		(void)client.RawEvents().Emit(FrameEvent{.value = 2});
		return client.State(ChannelKind::Frame) == ClientChannelState::Disconnected;
	}));
	CHECK(client.RawEvents().Emit(FrameEvent{.value = 3}) == EmitResult::Unavailable);
	CHECK(events.Count(ipc::ClientEvent::Kind::Disconnected) == 1);
}

TEST_CASE("ipc transport: duplex client shuts down with its I/O thread running", "[unit][ci][ipc]")
{
	RecordingHandler overlay(ChannelKind::Overlay);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(overlay);
	reactor.Start();
	{
		ipc::ClientRuntime client(ClientConfigFor(reactor));
		client.SetRecordHandler(ChannelKind::Overlay, kControlType, [](const PacketHeader&, PacketReader& reader) {
			(void)reader.Read<ControlRecord>();
			reader.ExpectEnd();
		});
		client.Connect(ChannelKind::Overlay);
		REQUIRE(WaitFor([&] { return client.State(ChannelKind::Overlay) == ClientChannelState::Active; }));
	}
	REQUIRE(WaitFor([&] { return overlay.Locked([&] { return overlay.disconnected == 1; }); }));
	CHECK(reactor.Snapshot().connections.at(0).closeReason == "peer closed");
}
