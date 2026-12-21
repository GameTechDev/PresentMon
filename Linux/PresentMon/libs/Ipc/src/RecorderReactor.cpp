// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/RecorderReactor.h>

#include "AsioSupport.h"

#include <CommonUtilities/MonotonicClock.h>
#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/RecorderLogEvent.h>

#include <asio/buffer.hpp>
#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>

#include <linux/sockios.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <exception>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <format>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace pmon::lin::ipc {
using namespace util;
using detail::SeqPacket;
using log::Level;

namespace {
/// Rejection kinds whose first occurrence is logged at warn (later ones at debug).
enum class RejectKind_ : uint8_t
{
	Peer,
	Protocol,
	Build,
	Channel,
	ProtocolError,
	Count,
};

/// One accepted connection. I/O-thread fields are touched only there; the rest is guarded by Impl::mutex.
struct Connection_
{
	explicit Connection_(SeqPacket::socket accepted)
		: socket(std::move(accepted))
	{}

	SeqPacket::socket socket;
	/// Receive buffer sized to the channel's datagram limit (the Connection limit before Hello).
	std::vector<std::byte> rx;
	/// Identity (filled from Hello; I/O thread writes it before handlers see it).
	ConnectionInfo info;
	/// I/O thread: false once closed.
	bool open = true;
	/// I/O thread: an asynchronous send is in flight.
	bool sending = false;
	/// I/O thread: receive-sequence tracking.
	std::optional<uint64_t> lastSequence;
	/// I/O thread: next recorder-to-framework packet sequence.
	uint64_t sendSequence = 0;
	/// I/O thread: datagram of the send in flight.
	std::vector<std::byte> inflight;
	/// Guarded by Impl::mutex: snapshot fields and pending sends.
	RecorderConnectionSnapshot stats;
	std::deque<PacketEncoder> queue;
};
} // namespace

void IChannelHandler::OnDropped(const ConnectionInfo&, const DroppedReport&) {}

bool IChannelHandler::OnPacketWithFd(const ConnectionInfo&, const PacketHeader&, PacketReader&, OwnedFd)
{
	return false;
}

void RawEventDispatcher::Unregister(const uint64_t token)
{
	const std::unique_lock lock(mutex_);
	std::erase_if(handlers_, [token](const Entry_& entry) { return entry.token == token; });
}

bool RawEventDispatcher::Dispatch(const ConnectionInfo& connection, const PacketHeader& header,
								  PacketReader& reader) const
{
	const std::shared_lock lock(mutex_);
	// A live handler wins over a declaration whatever the registration order: scan on past a declaration.
	const Entry_* target = nullptr;
	for (const Entry_& entry : handlers_) {
		if (entry.messageType != header.messageType) {
			continue;
		}
		target = &entry;
		if (!entry.declared) {
			break;
		}
	}
	if (target == nullptr) {
		return false;
	}
	// A batch repeats (RawEventHeader, payload) until the datagram ends; a single record is a batch of one.
	const bool batch = (header.flags & kPacketFlagBatch) != 0;
	do {
		const RawEventHeader eventHeader = reader.Read<RawEventHeader>();
		if (target->declared) {
			undelivered_.fetch_add(1, std::memory_order_relaxed);
			target->undelivered->fetch_add(1, std::memory_order_relaxed);
		}
		target->decode(connection, eventHeader, reader);
	} while (batch && !reader.AtEnd());
	return true;
}

std::vector<UndeliveredTypeCount> RawEventDispatcher::UndeliveredByType() const
{
	const std::shared_lock lock(mutex_);
	std::vector<UndeliveredTypeCount> counts;
	for (const Entry_& entry : handlers_) {
		if (entry.declared) {
			counts.push_back(UndeliveredTypeCount{
				.messageType = entry.messageType,
				.records = entry.undelivered->load(std::memory_order_relaxed),
			});
		}
	}
	return counts;
}

struct RecorderReactor::Impl
{
	explicit Impl(RecorderReactorOptions optionsIn)
		: options(std::move(optionsIn))
		, allowedUid(options.allowedUid.value_or((uint32_t)getuid()))
	{
		counters.name = options.name;
	}

	RecorderReactorOptions options;
	const uint32_t allowedUid;
	asio::io_context io;
	std::optional<asio::executor_work_guard<asio::io_context::executor_type>> guard;
	std::optional<SeqPacket::acceptor> acceptor;
	/// Delays re-arming accept after a failure (EMFILE leaves the connection queued, so an immediate retry spins).
	std::optional<asio::steady_timer> acceptRetry;
	std::thread thread;
	std::atomic<bool> running{false};
	/// Datagrams read per readiness wakeup before other connections get a turn.
	static constexpr int kReceiveBurst_ = 64;
	/// Descriptors one recvmsg accepts (more than one per record is a protocol error).
	static constexpr std::size_t kMaxReceivedFds_ = 4;

	/// Handlers by ChannelKind value (set before Start).
	std::array<IChannelHandler*, 16> handlers{};
	uint64_t nextConnectionId = 1;
	/// I/O thread: first-occurrence flags per RejectKind_.
	std::array<bool, (std::size_t)RejectKind_::Count> warned{};

	/// Guards everything below.
	mutable std::mutex mutex;
	std::string socketSpec;
	/// Listener counters (connections are filled at snapshot time).
	RecorderReactorSnapshot counters;
	std::map<uint64_t, std::shared_ptr<Connection_>> connections;
	std::deque<RecorderConnectionSnapshot> closed;
	/// Final counters from closed Frame connections, retained independently of `closed`.
	RecorderChannelTotals closedFrame;
	/// Final counters from closed Overlay connections, retained independently of `closed`.
	RecorderChannelTotals closedOverlay;

	[[nodiscard]] IChannelHandler* HandlerFor(const ChannelKind channel) const
	{
		const auto index = (std::size_t)channel;
		return index < handlers.size() ? handlers[index] : nullptr;
	}

	/// Selects the aggregate of a channel that contributes segment health from a Frame/Overlay pair, or null for
	/// other channels.
	[[nodiscard]] static RecorderChannelTotals* TotalsFor(const ChannelKind channel, RecorderChannelTotals& frame,
														  RecorderChannelTotals& overlay)
	{
		if (channel == ChannelKind::Frame) {
			return &frame;
		}
		if (channel == ChannelKind::Overlay) {
			return &overlay;
		}
		return nullptr;
	}

	/// Adds one connection's counters to a channel aggregate.
	static void AccumulateTotals(RecorderChannelTotals& totals, const RecorderConnectionSnapshot& stats)
	{
		totals.sequenceGaps += stats.sequenceGaps;
		totals.sendsDropped += stats.sendsDropped;
		totals.maxQueuedBytes = std::max(totals.maxQueuedBytes, stats.maxQueuedBytes);
	}

	/// Warn on the first occurrence of `kind`, debug afterwards.
	[[nodiscard]] Level RejectLevel(const RejectKind_ kind)
	{
		bool& seen = warned[(std::size_t)kind];
		const Level level = seen ? Level::Debug : Level::Warn;
		seen = true;
		return level;
	}

	[[nodiscard]] diag::LogFields ConnectionFields(const Connection_& connection) const
	{
		return diag::LogFields{}
			.Add("listener", options.name)
			.Add("connection_id", connection.info.connectionId)
			.Add("channel", ChannelKindToken(connection.info.channel))
			.Add("pid", connection.info.pid);
	}

	/// Waits for the (non-blocking) listener to become readable, then drains it with accept4, which sets
	/// close-on-exec atomically (Asio's accept cannot, and a recorder fork between accept and fcntl would leak the
	/// connection across exec).
	void StartAccept()
	{
		acceptor->async_wait(SeqPacket::acceptor::wait_read, [this](asio::error_code ec) {
			if (ec == asio::error::operation_aborted || !acceptor->is_open()) {
				return;
			}
			while (!ec) {
				const int fd = accept4(acceptor->native_handle(), nullptr, nullptr, SOCK_CLOEXEC);
				if (fd < 0) {
					if (errno == EAGAIN || errno == EWOULDBLOCK) {
						break;
					}
					if (errno != EINTR && errno != ECONNABORTED) {
						ec = asio::error_code(errno, asio::system_category());
					}
					continue;
				}
				SeqPacket::socket socket(io);
				socket.assign(SeqPacket(), fd, ec);
				if (ec) {
					(void)::close(fd);
					break;
				}
				OnAccept(std::move(socket));
			}
			if (ec) {
				diag::LogEvent(Level::Debug, diag::kIpcAccept, diag::LogFields{}.Add("listener", options.name),
							   "ipc {}: accept failed: {}", options.name, ec.message());
				acceptRetry.emplace(io, std::chrono::milliseconds(100));
				acceptRetry->async_wait([this](const asio::error_code& waitEc) {
					if (!waitEc && acceptor->is_open()) {
						StartAccept();
					}
				});
				return;
			}
			StartAccept();
		});
	}

	void OnAccept(SeqPacket::socket socket)
	{
		const std::optional<ucred> peer = detail::PeerCredentials(socket.native_handle());
		if (!peer || peer->uid != allowedUid) {
			{
				const std::lock_guard lock(mutex);
				++counters.peerRejected;
			}
			const uint32_t peerPid = peer ? (uint32_t)peer->pid : 0;
			diag::LogEvent(RejectLevel(RejectKind_::Peer), diag::kIpcPeerRejected,
						   diag::LogFields{}
							   .Add("listener", options.name)
							   .Add("peer_uid", peer ? (int64_t)peer->uid : -1)
							   .Add("peer_pid", peerPid),
						   "ipc {}: refused peer pid={} (uid check)", options.name, peerPid);
			asio::error_code ignored;
			socket.close(ignored);
			return;
		}
		asio::error_code ec;
		socket.non_blocking(true, ec);
		auto connection = std::make_shared<Connection_>(std::move(socket));
		connection->rx.resize(MaxDatagramBytes(ChannelKind::Connection));
		connection->info.connectionId = nextConnectionId++;
		connection->info.peerPid = (uint32_t)peer->pid;
		connection->stats.connectionId = connection->info.connectionId;
		connection->stats.peerPid = connection->info.peerPid;
		connection->stats.acceptedNs = MonotonicNowNs();
		{
			const std::lock_guard lock(mutex);
			++counters.accepted;
			connections.emplace(connection->info.connectionId, connection);
		}
		diag::LogEvent(Level::Debug, diag::kIpcAccept,
					   diag::LogFields{}
						   .Add("listener", options.name)
						   .Add("connection_id", connection->info.connectionId)
						   .Add("peer_pid", connection->info.peerPid),
					   "ipc {}: accepted connection {} from pid={}", options.name, connection->info.connectionId,
					   connection->info.peerPid);
		StartReceive(connection);
	}

	/// Waits for readability; datagrams are read with recvmsg so SCM_RIGHTS descriptors arrive with their record.
	void StartReceive(const std::shared_ptr<Connection_>& connection)
	{
		connection->socket.async_wait(SeqPacket::socket::wait_read,
									  [this, connection](const asio::error_code& ec) { OnReadable(connection, ec); });
	}

	/// Reads up to kReceiveBurst_ queued datagrams (other connections get their turn), then waits again.
	void OnReadable(const std::shared_ptr<Connection_>& connection, const asio::error_code& ec)
	{
		if (!connection->open || ec == asio::error::operation_aborted) {
			return;
		}
		if (ec) {
			Close(*connection, "receive failed: " + ec.message());
			return;
		}
		for (int i = 0; i < kReceiveBurst_ && connection->open; ++i) {
			iovec iov{.iov_base = connection->rx.data(), .iov_len = connection->rx.size()};
			alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int) * kMaxReceivedFds_)> control{};
			msghdr message{};
			message.msg_iov = &iov;
			message.msg_iovlen = 1;
			message.msg_control = control.data();
			message.msg_controllen = control.size();
			const ssize_t n = ::recvmsg(connection->socket.native_handle(), &message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
			if (n < 0 && errno == EINTR) {
				continue;
			}
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				break;
			}
			std::vector<OwnedFd> fds;
			for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr; header = CMSG_NXTHDR(&message, header)) {
				if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) {
					continue;
				}
				const std::size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
				for (std::size_t k = 0; k < count; ++k) {
					int fd = -1;
					std::memcpy(&fd, CMSG_DATA(header) + k * sizeof(int), sizeof(int));
					fds.emplace_back(fd);
				}
			}
			if (n <= 0) {
				Close(*connection, n < 0 ? "receive failed: " + std::string(std::strerror(errno)) : "peer closed");
				return;
			}
			OnDatagram(connection, (std::size_t)n, message.msg_flags, std::move(fds));
		}
		if (connection->open) {
			StartReceive(connection);
		}
	}

	/// Accounts and dispatches one received datagram of `n` bytes with its descriptors.
	void OnDatagram(const std::shared_ptr<Connection_>& connection, const std::size_t n, const int flags,
					std::vector<OwnedFd> fds)
	{
		int queued = 0;
		const bool sampled = ioctl(connection->socket.native_handle(), SIOCINQ, &queued) == 0;
		{
			const std::lock_guard lock(mutex);
			RecorderConnectionSnapshot& stats = connection->stats;
			++stats.packetsReceived;
			stats.bytesReceived += n;
			if (sampled) {
				stats.queuedBytes = (uint64_t)queued;
				stats.maxQueuedBytes = std::max(stats.maxQueuedBytes, stats.queuedBytes);
			}
		}
		if ((flags & MSG_TRUNC) != 0) {
			ProtocolError(*connection, &RecorderReactorSnapshot::oversized,
						  std::format("datagram larger than the {} byte limit", connection->rx.size()));
			return;
		}
		if ((flags & MSG_CTRUNC) != 0 || fds.size() > 1) {
			ProtocolError(*connection, nullptr, "record carried more than one descriptor");
			return;
		}
		try {
			HandleDatagram(connection, std::span<const std::byte>(connection->rx.data(), n),
						   fds.empty() ? OwnedFd{} : std::move(fds.front()));
		} catch (const DecodeError& e) {
			ProtocolError(*connection, &RecorderReactorSnapshot::malformed,
						  std::string("malformed record: ") + e.what());
		} catch (const std::exception& e) {
			ProtocolError(*connection, nullptr, std::string("handler failed: ") + e.what());
		}
	}

	void HandleDatagram(const std::shared_ptr<Connection_>& connection, const std::span<const std::byte> datagram,
						OwnedFd fd)
	{
		PacketReader reader(datagram);
		const PacketHeader header = reader.Read<PacketHeader>();
		const bool awaitingHello = connection->stats.state == RecorderConnectionState::AwaitingHello;
		if (header.magic != kPacketMagic) {
			throw DecodeError(std::format("bad packet magic {:#010x}", header.magic));
		}
		if (fd.Valid() && (awaitingHello || header.channel == ChannelKind::Connection)) {
			ProtocolError(*connection, nullptr, "transport record carried a descriptor");
			return;
		}
		if (awaitingHello) {
			OnFirstRecord(*connection, header, reader);
			return;
		}
		if (header.protocolVersion != kProtocolVersion) {
			throw DecodeError(std::format("protocol version changed to {} mid-connection", header.protocolVersion));
		}
		if ((header.flags & kPacketFlagUnsequenced) == 0) {
			TrackSequence(*connection, header.sequence);
		}
		IChannelHandler& handler = *HandlerFor(connection->info.channel);
		if (header.channel == ChannelKind::Connection) {
			if (header.messageType != (uint16_t)TransportMessage::Dropped) {
				ProtocolError(*connection, &RecorderReactorSnapshot::unknownMessages,
							  std::format("unexpected transport message {:#06x}", header.messageType));
				return;
			}
			const DroppedReport report = reader.Read<DroppedReport>();
			reader.ExpectEnd();
			{
				const std::lock_guard lock(mutex);
				++connection->stats.dropReports;
				connection->stats.droppedReported += report.count;
			}
			handler.OnDropped(connection->info, report);
			return;
		}
		if (header.channel != connection->info.channel) {
			ProtocolError(*connection, nullptr,
						  std::format("{} record on a {} connection", ChannelKindToken(header.channel),
									  ChannelKindToken(connection->info.channel)));
			return;
		}
		const bool known = fd.Valid() ? handler.OnPacketWithFd(connection->info, header, reader, std::move(fd))
									  : handler.OnPacket(connection->info, header, reader);
		if (!known) {
			ProtocolError(*connection, &RecorderReactorSnapshot::unknownMessages,
						  std::format("unknown message type {:#06x}", header.messageType));
			return;
		}
		reader.ExpectEnd();
	}

	void TrackSequence(Connection_& connection, const uint64_t sequence)
	{
		const std::optional<uint64_t> last = std::exchange(connection.lastSequence, sequence);
		if (!last) {
			return;
		}
		const std::lock_guard lock(mutex);
		if (sequence > *last + 1) {
			connection.stats.sequenceGaps += sequence - *last - 1;
		} else if (sequence <= *last) {
			// Concurrent injected framework senders stamp just before they send, so a late packet fills a hole already
			// counted as a gap (seqpacket never duplicates).
			++connection.stats.sequenceReordered;
			if (sequence < *last && connection.stats.sequenceGaps > 0) {
				--connection.stats.sequenceGaps;
			}
			connection.lastSequence = *last;
		}
	}

	/// Hello handling: the first record must be Hello of this exact protocol version and build.
	void OnFirstRecord(Connection_& connection, const PacketHeader& header, PacketReader& reader)
	{
		connection.lastSequence = header.sequence;
		if (header.protocolVersion != kProtocolVersion) {
			// Nothing after the header can be trusted to decode.
			Reject(connection, WelcomeStatus::ProtocolMismatch, std::format("protocol {}", header.protocolVersion));
			return;
		}
		if (header.channel != ChannelKind::Connection || header.messageType != (uint16_t)TransportMessage::Hello) {
			ProtocolError(connection, nullptr, "first record was not Hello");
			return;
		}
		const Hello hello = reader.Read<Hello>();
		reader.ExpectEnd();
		connection.info.channel = hello.channel;
		connection.info.api = hello.api;
		// Presenter lock, overlay target, and ingest key on this pid, so it comes from the kernel, not the client.
		connection.info.pid = connection.info.peerPid;
		connection.info.helloPid = hello.pid;
		connection.info.frameworkInstanceId = hello.frameworkInstanceId;
		connection.info.forkGeneration = hello.forkGeneration;
		{
			const std::lock_guard lock(mutex);
			RecorderConnectionSnapshot& stats = connection.stats;
			stats.channel = hello.channel;
			stats.api = hello.api;
			stats.pid = connection.info.pid;
			stats.helloPid = hello.pid;
			stats.frameworkInstanceId = hello.frameworkInstanceId;
			stats.forkGeneration = hello.forkGeneration;
			stats.peerBuild = hello.build.label.Str();
		}
		if (hello.build.hash != options.build.hash) {
			Reject(connection, WelcomeStatus::BuildMismatch, hello.build.label.Str());
			return;
		}
		IChannelHandler* handler = HandlerFor(hello.channel);
		if (hello.channel == ChannelKind::Connection || !IsKnownChannelKind(hello.channel) || handler == nullptr) {
			Reject(connection, WelcomeStatus::UnknownChannel, hello.build.label.Str());
			return;
		}
		if (!SendWelcome(connection, WelcomeStatus::Accepted)) {
			return;
		}
		connection.rx.resize(MaxDatagramBytes(hello.channel));
		{
			const std::lock_guard lock(mutex);
			connection.stats.state = RecorderConnectionState::Active;
			connection.stats.welcome = WelcomeStatus::Accepted;
		}
		if (hello.pid != connection.info.pid) {
			diag::LogEvent(Level::Info, diag::kIpcHello, ConnectionFields(connection).Add("hello_pid", hello.pid),
						   "ipc {}: Hello claims pid={} but the peer is pid={} (pid namespace or forged Hello); using "
						   "pid={}",
						   options.name, hello.pid, connection.info.pid, connection.info.pid);
		}
		diag::LogEvent(Level::Info, diag::kIpcHello,
					   ConnectionFields(connection)
						   .Add("api", GraphicsApiToken(hello.api))
						   .Add("fork_generation", hello.forkGeneration)
						   .Add("framework_instance", std::format("{:016x}", hello.frameworkInstanceId)),
					   "ipc {}: {} channel connected (pid={} connection={})", options.name,
					   ChannelKindToken(hello.channel), connection.info.pid, connection.info.connectionId);
		handler->OnConnected(connection.info);
	}

	/// Sends Welcome synchronously (the first recorder send on the connection; nothing else can be in flight).
	[[nodiscard]] bool SendWelcome(Connection_& connection, const WelcomeStatus status)
	{
		const Welcome welcome{
			.status = status,
			.recorderPid = (uint32_t)getpid(),
			.connectionId = status == WelcomeStatus::Accepted ? connection.info.connectionId : 0,
			.recorderBuild = options.build,
		};
		const uint64_t sequence = connection.sendSequence++;
		const std::vector<std::byte> bytes =
			EncodePacketToVector(PacketHeader{.channel = ChannelKind::Connection,
											  .messageType = (uint16_t)TransportMessage::Welcome,
											  .sequence = sequence},
								 welcome);
		asio::error_code ec;
		const std::size_t n = connection.socket.send(asio::buffer(bytes), 0, ec);
		const bool sent = !ec && n == bytes.size();
		if (!sent) {
			Close(connection, "welcome send failed: " + (ec ? ec.message() : std::string("short send")));
			return false;
		}
		const std::lock_guard lock(mutex);
		++connection.stats.packetsSent;
		connection.stats.bytesSent += n;
		return true;
	}

	void Reject(Connection_& connection, const WelcomeStatus status, const std::string& peerBuild)
	{
		RejectKind_ kind = RejectKind_::Channel;
		{
			const std::lock_guard lock(mutex);
			switch (status) {
			case WelcomeStatus::ProtocolMismatch:
				++counters.rejectedProtocol;
				kind = RejectKind_::Protocol;
				break;
			case WelcomeStatus::BuildMismatch:
				++counters.rejectedBuild;
				kind = RejectKind_::Build;
				break;
			case WelcomeStatus::UnknownChannel:
			case WelcomeStatus::Accepted:
				++counters.rejectedChannel;
				break;
			}
			connection.stats.state = RecorderConnectionState::Rejected;
			connection.stats.welcome = status;
		}
		diag::LogEvent(RejectLevel(kind), diag::kIpcHelloRejected,
					   ConnectionFields(connection)
						   .Add("status", WelcomeStatusToken(status))
						   .Add("peer_build", peerBuild)
						   .Add("recorder_build", options.build.label.Str()),
					   "ipc {}: rejected {} hello from pid={}: {} (peer build '{}', recorder build '{}')", options.name,
					   ChannelKindToken(connection.info.channel), connection.info.pid, WelcomeStatusToken(status),
					   peerBuild, options.build.label.Str());
		if (SendWelcome(connection, status)) {
			Close(connection, std::string("hello rejected: ") + WelcomeStatusToken(status));
		}
	}

	/// Counts a protocol violation (plus the `detailCounter` breakdown when given) and closes the connection.
	void ProtocolError(Connection_& connection, uint64_t RecorderReactorSnapshot::* detailCounter,
					   const std::string& reason)
	{
		if (!connection.open) {
			return;
		}
		{
			const std::lock_guard lock(mutex);
			++counters.protocolErrors;
			if (detailCounter != nullptr) {
				++(counters.*detailCounter);
			}
		}
		diag::LogEvent(RejectLevel(RejectKind_::ProtocolError), diag::kIpcProtocolError,
					   ConnectionFields(connection).Add("reason", reason), "ipc {}: closing connection {} (pid={}): {}",
					   options.name, connection.info.connectionId, connection.info.pid, reason);
		Close(connection, reason);
	}

	/// Closes `connection` on the I/O thread: aborts its operations, moves its stats to the closed history, and
	/// tells its handler when it was routed.
	void Close(Connection_& connection, const std::string& reason)
	{
		if (!connection.open) {
			return;
		}
		connection.open = false;
		bool routed = false;
		uint64_t packets = 0;
		std::shared_ptr<Connection_> keepAlive;
		{
			const std::lock_guard lock(mutex);
			RecorderConnectionSnapshot& stats = connection.stats;
			routed = stats.state == RecorderConnectionState::Active;
			if (stats.state != RecorderConnectionState::Rejected) {
				stats.state = RecorderConnectionState::Closed;
			}
			stats.closeReason = reason;
			stats.closedNs = MonotonicNowNs();
			packets = stats.packetsReceived;
			if (RecorderChannelTotals* totals = TotalsFor(stats.channel, closedFrame, closedOverlay)) {
				AccumulateTotals(*totals, stats);
			}
			closed.push_back(stats);
			while (closed.size() > options.closedHistory) {
				closed.pop_front();
			}
			connection.queue.clear();
			if (const auto it = connections.find(connection.info.connectionId); it != connections.end()) {
				keepAlive = std::move(it->second);
				connections.erase(it);
			}
		}
		// Closed after the stats are final, so a peer that sees EOF also sees the close in snapshots.
		asio::error_code ignored;
		connection.socket.close(ignored);
		diag::LogEvent(routed ? Level::Info : Level::Debug, diag::kIpcClosed,
					   ConnectionFields(connection).Add("reason", reason).Add("packets", packets),
					   "ipc {}: {} connection {} closed (pid={}): {}", options.name,
					   ChannelKindToken(connection.info.channel), connection.info.connectionId, connection.info.pid,
					   reason);
		if (routed) {
			HandlerFor(connection.info.channel)->OnDisconnected(connection.info);
		}
	}

	/// Starts the next pending send of `connection` when none is in flight (I/O thread).
	void Pump(const std::shared_ptr<Connection_>& connection)
	{
		while (connection->open && !connection->sending) {
			PacketEncoder encoder;
			{
				const std::lock_guard lock(mutex);
				if (!connection->queue.empty()) {
					encoder = std::move(connection->queue.front());
					connection->queue.pop_front();
				}
			}
			if (!encoder) {
				return;
			}
			const uint64_t sequence = connection->sendSequence++;
			connection->inflight = encoder(sequence);
			if (connection->inflight.empty() ||
				connection->inflight.size() > MaxDatagramBytes(connection->info.channel)) {
				diag::LogEvent(Level::Error, diag::kIpcMalformed,
							   ConnectionFields(*connection).Add("size", connection->inflight.size()),
							   "ipc {}: dropping a {} byte recorder record that exceeds the channel limit",
							   options.name, connection->inflight.size());
				const std::lock_guard lock(mutex);
				++connection->stats.sendsDropped;
				continue;
			}
			connection->sending = true;
			connection->socket.async_send(asio::buffer(connection->inflight), 0,
										  [this, connection](const asio::error_code& ec, const std::size_t n) {
											  connection->sending = false;
											  if (ec == asio::error::operation_aborted || !connection->open) {
												  return;
											  }
											  if (ec) {
												  Close(*connection, "send failed: " + ec.message());
												  return;
											  }
											  {
												  const std::lock_guard lock(mutex);
												  ++connection->stats.packetsSent;
												  connection->stats.bytesSent += n;
											  }
											  Pump(connection);
										  });
		}
	}

	/// Posts a pump of `connectionId` to the I/O thread.
	void SchedulePump(const uint64_t connectionId)
	{
		asio::post(io, [this, connectionId] {
			std::shared_ptr<Connection_> connection;
			{
				const std::lock_guard lock(mutex);
				if (const auto it = connections.find(connectionId); it != connections.end()) {
					connection = it->second;
				}
			}
			if (connection) {
				Pump(connection);
			}
		});
	}

	/// Closes the listener and every connection (I/O thread, during Stop).
	void Shutdown()
	{
		asio::error_code ignored;
		if (acceptor) {
			acceptor->close(ignored);
		}
		if (acceptRetry) {
			acceptRetry->cancel();
		}
		std::vector<std::shared_ptr<Connection_>> open;
		{
			const std::lock_guard lock(mutex);
			for (const auto& entry : connections) {
				open.push_back(entry.second);
			}
		}
		for (const std::shared_ptr<Connection_>& connection : open) {
			Close(*connection, "reactor stopped");
		}
		guard.reset();
	}
};

RecorderReactor::RecorderReactor(RecorderReactorOptions options)
	: impl_(std::make_shared<Impl>(std::move(options)))
{}

RecorderReactor::~RecorderReactor() { Stop(); }

void RecorderReactor::AddHandler(IChannelHandler& handler)
{
	const auto index = (std::size_t)handler.Kind();
	if (index < impl_->handlers.size()) {
		impl_->handlers[index] = &handler;
	}
}

void RecorderReactor::Start()
{
	if (impl_->running.load(std::memory_order_acquire)) {
		return;
	}
	// `@<prefix><pid>/<salt>`: the pid keeps concurrent hosts apart, the salt keeps a restarted recorder from
	// inheriting connects aimed at a previous listener of the same pid.
	std::array<unsigned char, 3> salt{};
	if (getrandom(salt.data(), salt.size(), GRND_NONBLOCK) < 0) {
		for (unsigned char& b : salt) {
			b = (unsigned char)(random() & 0xFF);
		}
	}
	const std::string spec =
		std::format("@{}{}/{:02x}{:02x}{:02x}", impl_->options.socketPrefix, getpid(), salt[0], salt[1], salt[2]);
	const std::optional<SeqPacket::endpoint> endpoint = detail::AbstractEndpoint(spec);
	if (!endpoint) {
		throw std::system_error(EINVAL, std::generic_category(), "ipc listener spec " + spec);
	}
	const int listenerFd = detail::OpenCloseOnExecSocket(SOCK_NONBLOCK);
	if (listenerFd < 0) {
		throw std::system_error(errno, std::generic_category(), "ipc listener socket");
	}
	impl_->acceptor.emplace(impl_->io, endpoint->protocol(), listenerFd);
	impl_->acceptor->bind(*endpoint);
	impl_->acceptor->listen(asio::socket_base::max_listen_connections);
	{
		const std::lock_guard lock(impl_->mutex);
		impl_->socketSpec = spec;
		impl_->counters.socketSpec = spec;
	}
	impl_->guard.emplace(asio::make_work_guard(impl_->io));
	impl_->StartAccept();
	impl_->running.store(true, std::memory_order_release);
	impl_->thread = std::thread([impl = impl_.get()] {
		// A throwing connect/disconnect handler or packet encoder must not terminate the recorder; io_context can
		// resume after a handler exception.
		for (;;) {
			try {
				impl->io.run();
				return;
			} catch (const std::exception& e) {
				diag::LogEvent(Level::Error, diag::kIpcHandlerFailed,
							   diag::LogFields{}.Add("listener", impl->options.name).Add("reason", e.what()),
							   "ipc {}: I/O handler failed: {}", impl->options.name, e.what());
			}
		}
	});
	diag::LogEvent(Level::Info, diag::kIpcAccept,
				   diag::LogFields{}.Add("listener", impl_->options.name).Add("spec", spec), "ipc {}: listening on {}",
				   impl_->options.name, spec);
}

void RecorderReactor::Stop()
{
	if (impl_->running.exchange(false, std::memory_order_acq_rel)) {
		asio::post(impl_->io, [impl = impl_.get()] { impl->Shutdown(); });
	}
	if (impl_->thread.joinable()) {
		impl_->thread.join();
	}
}

std::string RecorderReactor::SocketSpec() const
{
	const std::lock_guard lock(impl_->mutex);
	return impl_->socketSpec;
}

bool RecorderReactor::Running() const { return impl_->running.load(std::memory_order_acquire); }

bool RecorderReactor::PostQueued(const uint64_t connectionId, PacketEncoder encoder)
{
	if (!Running()) {
		return false;
	}
	{
		const std::lock_guard lock(impl_->mutex);
		const auto it = impl_->connections.find(connectionId);
		if (it == impl_->connections.end()) {
			return false;
		}
		if (it->second->queue.size() >= impl_->options.maxQueuedSends) {
			++it->second->stats.sendsDropped;
			return false;
		}
		it->second->queue.push_back(std::move(encoder));
	}
	impl_->SchedulePump(connectionId);
	return true;
}

void RecorderReactor::CloseConnection(const uint64_t connectionId, std::string reason)
{
	if (!Running()) {
		return;
	}
	asio::post(impl_->io, [impl = impl_.get(), connectionId, reason = std::move(reason)] {
		std::shared_ptr<Connection_> connection;
		{
			const std::lock_guard lock(impl->mutex);
			if (const auto it = impl->connections.find(connectionId); it != impl->connections.end()) {
				connection = it->second;
			}
		}
		if (connection) {
			impl->Close(*connection, reason);
		}
	});
}

RecorderReactorSnapshot RecorderReactor::Snapshot() const
{
	const std::lock_guard lock(impl_->mutex);
	RecorderReactorSnapshot snapshot = impl_->counters;
	snapshot.frame = impl_->closedFrame;
	snapshot.overlay = impl_->closedOverlay;
	snapshot.running = Running();
	snapshot.openConnections = impl_->connections.size();
	snapshot.connections.reserve(impl_->connections.size() + impl_->closed.size());
	for (const auto& entry : impl_->connections) {
		const RecorderConnectionSnapshot& stats = entry.second->stats;
		snapshot.connections.push_back(stats);
		if (RecorderChannelTotals* totals = Impl::TotalsFor(stats.channel, snapshot.frame, snapshot.overlay)) {
			Impl::AccumulateTotals(*totals, stats);
		}
	}
	snapshot.connections.insert(snapshot.connections.end(), impl_->closed.begin(), impl_->closed.end());
	std::ranges::sort(snapshot.connections, {}, &RecorderConnectionSnapshot::connectionId);
	return snapshot;
}

void RecorderReactor::ResetQueuedBytePeaks()
{
	const std::lock_guard lock(impl_->mutex);
	impl_->closedFrame.maxQueuedBytes = 0;
	impl_->closedOverlay.maxQueuedBytes = 0;
	for (const auto& entry : impl_->connections) {
		RecorderConnectionSnapshot& stats = entry.second->stats;
		stats.maxQueuedBytes = stats.queuedBytes;
	}
}
} // namespace pmon::lin::ipc
