// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/ClientRuntime.h>

#include "AsioSupport.h"

#include <Ipc/PacketCodec.h>
#include <Ipc/RawEventPublisher.h>

#include <CommonUtilities/sys/ForkGeneration.h>

#include <asio/buffer.hpp>
#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/local/seq_packet_protocol.hpp>

#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <ranges>
#include <thread>
#include <utility>
#include <vector>

namespace pmon::lin::ipc {
using namespace util;
using detail::SeqPacket;
namespace rn = std::ranges;

namespace {
/// Channel table size (ChannelKind values index it directly).
constexpr std::size_t kChannelSlots = 16;
/// Distinct lossy streams tracked per channel; further message types share the last slot.
constexpr std::size_t kDropStreams = 8;
/// Receive buffer of an outbound channel's Welcome poll.
constexpr std::size_t kWelcomeBytes = 512;

[[nodiscard]] std::size_t SlotIndex_(const ChannelKind channel)
{
	const auto index = (std::size_t)channel;
	return index < kChannelSlots ? index : 0;
}

[[nodiscard]] bool IsBackpressure_(const asio::error_code& ec)
{
	return ec == asio::error::would_block || ec == asio::error::try_again || ec == asio::error::no_buffer_space ||
		   ec == asio::error::message_size;
}

/// I/O state of one fork generation: the io_context every socket of that generation belongs to, and the lazy
/// I/O thread running it (duplex channels only).
struct IoDomain_
{
	explicit IoDomain_(const uint32_t forkGeneration)
		: generation(forkGeneration)
	{}

	/// Fork generation the domain was created in.
	const uint32_t generation;
	/// Reactor for every socket of this generation.
	asio::io_context io;
	/// Keeps run() alive while the thread runs.
	std::optional<asio::executor_work_guard<asio::io_context::executor_type>> guard;
	/// Lazy I/O thread (joinable once started).
	std::thread thread;
	/// Thread lifecycle (read by snapshots).
	std::atomic<IoThreadState> state{IoThreadState::NotStarted};
};

/// One connection of one channel in one fork generation. Never destroyed while the runtime lives (a sender may hold
/// a pointer); a dead connection keeps its socket open so its fd number cannot be reused under a sender.
struct Link_
{
	Link_(const uint32_t forkGeneration, asio::io_context& io)
		: generation(forkGeneration)
		, socket(io)
	{}

	/// Fork generation the connection belongs to.
	const uint32_t generation;
	/// Connected socket (non-blocking; synchronous sends from any thread, receives on the I/O thread or under the
	/// Welcome poll flag only).
	SeqPacket::socket socket;
	/// Connection state.
	std::atomic<ClientChannelState> state{ClientChannelState::Idle};
	/// Recorder connection id from Welcome.
	std::atomic<uint64_t> connectionId{0};
	/// Welcome status seen (Accepted until a rejection).
	std::atomic<WelcomeStatus> welcome{WelcomeStatus::Accepted};
	/// Set while one thread polls an outbound channel for Welcome.
	std::atomic_flag polling = ATOMIC_FLAG_INIT;
	/// Duplex receive buffer and flags (I/O thread only). Sized to the largest Overlay datagram.
	std::array<std::byte, 4096> rx{};
	asio::socket_base::message_flags rxFlags = 0;
};

/// Pending loss of one lossy stream (message type 0 marks a free slot).
struct DropStream_
{
	std::atomic<uint16_t> messageType{0};
	std::atomic<uint64_t> pending{0};
};

/// One recorder-to-framework record handler registered before first use of its channel.
struct RecordHandlerSlot_
{
	ChannelKind channel = ChannelKind::Connection;
	uint16_t messageType = 0;
	/// Invoked on the I/O thread after framing validation.
	RecordHandler handler;
	/// Records delivered to `handler`.
	std::atomic<uint64_t> handled{0};
	/// Records whose handler threw.
	std::atomic<uint64_t> rejected{0};
};

/// Stable per-kind channel state.
struct Channel_
{
	ChannelKind kind = ChannelKind::Connection;
	/// Connection of the newest generation that used the channel (null before the first use).
	std::atomic<Link_*> link{nullptr};
	/// Receives recorder records (set by SetRecordHandler before first use).
	bool duplex = false;
	std::atomic<uint64_t> nextSequence{0};
	std::array<DropStream_, kDropStreams> drops{};
	/// Sum of DropStream_::pending.
	std::atomic<uint64_t> pendingDrops{0};
	std::atomic<uint32_t> connectAttempts{0};
	std::atomic<uint32_t> forkResets{0};
	std::atomic<uint64_t> sent{0};
	std::atomic<uint64_t> sentBytes{0};
	std::atomic<uint64_t> dropped{0};
	std::atomic<uint64_t> dropReports{0};
	std::atomic<uint64_t> dropsReported{0};
	std::atomic<uint64_t> sendErrors{0};
	std::atomic<uint64_t> received{0};
	std::atomic<uint64_t> receivedBytes{0};
	std::atomic<uint64_t> receiveRejected{0};

	/// Zeroes the counters (a forked child reports its own traffic).
	void ResetCounters()
	{
		for (std::atomic<uint64_t>* counter :
			 {&nextSequence, &pendingDrops, &sent, &sentBytes, &dropped, &dropReports, &dropsReported, &sendErrors,
			  &received, &receivedBytes, &receiveRejected}) {
			counter->store(0, std::memory_order_relaxed);
		}
		for (DropStream_& stream : drops) {
			stream.pending.store(0, std::memory_order_relaxed);
		}
		connectAttempts.store(0, std::memory_order_relaxed);
	}
};

/// Runtime state the fork handlers quiesce.
class ForkQuiescable_
{
public:
	/// Locks the runtime's cold-path mutex for fork prepare.
	virtual void LockAll() = 0;
	/// Inverse of LockAll (fork parent and child).
	virtual void UnlockAll() = 0;
	/// Fork child, before UnlockAll: closes every inherited IPC socket, so a child that neither execs nor uses IPC
	/// does not keep the parent's connections open after the parent exits.
	virtual void CloseInheritedSockets() = 0;
protected:
	~ForkQuiescable_() = default;
};

/// Every live runtime (guarded by gRuntimesMutex_).
std::mutex gRuntimesMutex_;
std::vector<ForkQuiescable_*>* gRuntimes_ = nullptr;
} // namespace

struct ClientRuntime::Impl final : ForkQuiescable_
{
	Impl(ClientRuntime& owner, ClientConfig configIn, ClientEventSink sink)
		: config(std::move(configIn))
		, events(std::move(sink))
		, publisher(owner)
	{
		for (std::size_t i = 0; i < kChannelSlots; ++i) {
			channels[i].kind = (ChannelKind)i;
		}
	}

	ClientConfig config;
	ClientEventSink events;
	std::array<Channel_, kChannelSlots> channels;
	/// Record handlers (registered before first use, then fixed aside from replacement).
	std::vector<std::unique_ptr<RecordHandlerSlot_>> handlers;
	/// Guards connecting, fork reset, domains, links, and handler registration.
	std::mutex coldMutex;
	/// Domain of the newest generation (null before the first connection).
	std::atomic<IoDomain_*> domain{nullptr};
	/// Every domain and link ever created by this process image (inherited ones are released, never destroyed).
	std::vector<std::unique_ptr<IoDomain_>> domains;
	std::vector<std::unique_ptr<Link_>> links;
	/// Random seed of the injected framework instance ids (inherited by forked children, whose pid differs).
	const uint64_t instanceSeed = detail::RandomU64();
	RawEventPublisher publisher;
	void LockAll() override { coldMutex.lock(); }
	void UnlockAll() override { coldMutex.unlock(); }

	void CloseInheritedSockets() override
	{
		// Released, never destroyed (see ResetForGenerationLocked), and dropped from the list so a second fork
		// before this child reconnects cannot close a reused fd number.
		for (std::unique_ptr<Link_>& link : links) {
			if (link->socket.is_open()) {
				(void)::close(link->socket.native_handle());
			}
			(void)link.release();
		}
		links.clear();
	}

	[[nodiscard]] Channel_& ChannelFor(const ChannelKind kind) { return channels[SlotIndex_(kind)]; }

	void Emit(const ClientEvent& event) const
	{
		if (events) {
			events(event);
		}
	}

	[[nodiscard]] RecordHandlerSlot_* FindHandler(const ChannelKind channel, const uint16_t messageType) const
	{
		for (const auto& slot : handlers) {
			if (slot->channel == channel && slot->messageType == messageType) {
				return slot.get();
			}
		}
		return nullptr;
	}

	/// Link of the current fork generation for `channel` (connecting on first use).
	[[nodiscard]] Link_& AcquireLink(Channel_& channel)
	{
		const uint32_t generation = sys::CurrentForkGeneration();
		Link_* link = channel.link.load(std::memory_order_acquire);
		if (link != nullptr && link->generation == generation) {
			return *link;
		}
		return ConnectForGeneration(channel, generation);
	}

	/// Cold path of AcquireLink: fork reset when needed, then one connect attempt and Hello for this generation.
	/// Events are emitted after the lock is released because the sink may log.
	[[nodiscard]] Link_& ConnectForGeneration(Channel_& channel, const uint32_t generation)
	{
		std::vector<ClientEvent> pending;
		Link_* result = nullptr;
		{
			const std::lock_guard lock(coldMutex);
			Link_* link = channel.link.load(std::memory_order_acquire);
			if (link != nullptr && link->generation == generation) {
				return *link;
			}
			ResetForGenerationLocked(generation, pending);
			result = &ConnectLocked(channel, generation, pending);
		}
		for (const ClientEvent& event : pending) {
			Emit(event);
		}
		return *result;
	}

	/// First cold-path entry in a forked child: abandons every inherited domain and link (the fork child handler
	/// already closed and released the links; objects are released, never destroyed, because their io_context may
	/// have been mid-operation in a thread that does not exist here) and resets channel and handler counters (the
	/// instance id follows from the new pid). Caller holds coldMutex.
	void ResetForGenerationLocked(const uint32_t generation, std::vector<ClientEvent>& pending)
	{
		IoDomain_* current = domain.load(std::memory_order_acquire);
		if (current == nullptr || current->generation == generation) {
			return;
		}
		for (Channel_& channel : channels) {
			Link_* link = channel.link.exchange(nullptr, std::memory_order_acq_rel);
			if (link == nullptr) {
				continue;
			}
			channel.ResetCounters();
			channel.forkResets.fetch_add(1, std::memory_order_relaxed);
			pending.push_back({.kind = ClientEvent::Kind::ForkReset, .channel = channel.kind, .value = generation});
		}
		for (std::unique_ptr<IoDomain_>& stale : domains) {
			(void)stale.release();
		}
		domains.clear();
		domain.store(nullptr, std::memory_order_release);
		for (const auto& slot : handlers) {
			slot->handled.store(0, std::memory_order_relaxed);
			slot->rejected.store(0, std::memory_order_relaxed);
		}
	}

	/// Domain of `generation`, created on demand. Caller holds coldMutex.
	[[nodiscard]] IoDomain_& DomainLocked(const uint32_t generation)
	{
		IoDomain_* current = domain.load(std::memory_order_acquire);
		if (current != nullptr && current->generation == generation) {
			return *current;
		}
		domains.push_back(std::make_unique<IoDomain_>(generation));
		domain.store(domains.back().get(), std::memory_order_release);
		return *domains.back();
	}

	/// Starts the domain's I/O thread once (signals blocked so application handlers never run on it).
	/// Caller holds coldMutex.
	static void EnsureIoThreadLocked(IoDomain_& ioDomain)
	{
		if (ioDomain.state.load(std::memory_order_acquire) != IoThreadState::NotStarted) {
			return;
		}
		ioDomain.guard.emplace(asio::make_work_guard(ioDomain.io));
		sigset_t all{};
		sigfillset(&all);
		sigset_t previous{};
		(void)pthread_sigmask(SIG_SETMASK, &all, &previous);
		ioDomain.thread = std::thread([&ioDomain] {
			// An exception escaping a receive handler would terminate the application; io_context can resume.
			for (;;) {
				try {
					ioDomain.io.run();
					break;
				} catch (const std::exception&) {
				}
			}
			ioDomain.state.store(IoThreadState::Stopped, std::memory_order_release);
		});
		(void)pthread_sigmask(SIG_SETMASK, &previous, nullptr);
		ioDomain.state.store(IoThreadState::Running, std::memory_order_release);
	}

	/// Connects `channel` for `generation` and sends Hello; the link is published even when the attempt fails so
	/// later sends see the final state without retrying. Caller holds coldMutex.
	[[nodiscard]] Link_& ConnectLocked(Channel_& channel, const uint32_t generation, std::vector<ClientEvent>& pending)
	{
		IoDomain_& ioDomain = DomainLocked(generation);
		links.push_back(std::make_unique<Link_>(generation, ioDomain.io));
		Link_& link = *links.back();
		channel.connectAttempts.fetch_add(1, std::memory_order_relaxed);

		const auto fail = [&](const ClientChannelState state, const ClientEvent::Kind kind, const int err) -> Link_& {
			link.state.store(state, std::memory_order_release);
			channel.link.store(&link, std::memory_order_release);
			pending.push_back({.kind = kind, .channel = channel.kind, .err = err});
			return link;
		};

		// Non-blocking before the connect and before any other thread can see the socket: a recorder whose accept
		// backlog is full fails the connect (EAGAIN) instead of stalling the application thread that made the first
		// send, sends never block, and starting async receives does not change the socket's blocking state. The
		// connect is a plain connect(2) because Asio's synchronous connect polls a would-block result to completion.
		const std::optional<SeqPacket::endpoint> endpoint = detail::AbstractEndpoint(config.socketSpec);
		if (!endpoint) {
			return fail(ClientChannelState::ConnectFailed, ClientEvent::Kind::ConnectFailed, EINVAL);
		}
		asio::error_code ec;
		const int fd = detail::OpenCloseOnExecSocket(SOCK_NONBLOCK);
		if (fd < 0 || ::connect(fd, endpoint->data(), (socklen_t)endpoint->size()) != 0) {
			ec = asio::error_code(errno, asio::system_category());
			if (fd >= 0) {
				(void)close(fd);
			}
		} else if (link.socket.assign(SeqPacket(), fd, ec); ec) {
			(void)close(fd);
		} else {
			link.socket.non_blocking(true, ec);
		}
		if (ec) {
			return fail(ClientChannelState::ConnectFailed, ClientEvent::Kind::ConnectFailed, ec.value());
		}

		// Hello is the first record on every connection.
		const Hello hello{
			.channel = channel.kind,
			.api = config.api,
			.pid = (uint32_t)getpid(),
			.forkGeneration = generation,
			.frameworkInstanceId = InstanceIdFor(generation),
			.build = config.build,
		};
		const PacketHeader header{
			.channel = ChannelKind::Connection,
			.messageType = (uint16_t)TransportMessage::Hello,
			.sequence = channel.nextSequence.fetch_add(1, std::memory_order_relaxed),
		};
		std::array<std::byte, MaxDatagramBytes(ChannelKind::Connection)> helloBytes{};
		const std::size_t helloSize = EncodePacket(helloBytes, header, hello);
		const std::size_t sentSize = link.socket.send(asio::buffer(helloBytes.data(), helloSize), 0, ec);
		const bool helloSent = !ec && helloSize != 0 && sentSize == helloSize;
		if (!helloSent) {
			return fail(ClientChannelState::Disconnected, ClientEvent::Kind::Disconnected, ec ? ec.value() : EMSGSIZE);
		}
		channel.sent.fetch_add(1, std::memory_order_relaxed);
		channel.sentBytes.fetch_add(helloSize, std::memory_order_relaxed);
		link.state.store(ClientChannelState::AwaitingWelcome, std::memory_order_release);
		channel.link.store(&link, std::memory_order_release);
		pending.push_back({.kind = ClientEvent::Kind::Connected,
						   .channel = channel.kind,
						   .value = (uint64_t)link.socket.native_handle()});

		// Duplex channels hand the socket's receive side to the I/O thread (which also reads Welcome).
		if (channel.duplex) {
			EnsureIoThreadLocked(ioDomain);
			StartReceive(channel, link);
		}
		return link;
	}

	/// injected framework instance id for `generation`: a pure function of the seed, pid, and generation, so concurrent
	/// callers agree without a lock (which a fork could leave held) and a forked child gets a new id.
	[[nodiscard]] uint64_t InstanceIdFor(const uint32_t generation) const
	{
		// SplitMix64 finalizer.
		uint64_t z = instanceSeed ^ ((uint64_t)getpid() << 32) ^ generation;
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
		z ^= z >> 31;
		return z != 0 ? z : 1;
	}

	/// Applies a Welcome (or a record that should have been one) to `link`; returns the event to emit.
	[[nodiscard]] std::optional<ClientEvent> ApplyWelcome(Channel_& channel, Link_& link,
														  const std::span<const std::byte> datagram)
	{
		try {
			PacketReader reader(datagram);
			const PacketHeader header = reader.Read<PacketHeader>();
			if (header.magic != kPacketMagic) {
				throw DecodeError("bad packet magic");
			}
			if (header.protocolVersion != kProtocolVersion) {
				link.welcome.store(WelcomeStatus::ProtocolMismatch, std::memory_order_relaxed);
				link.state.store(ClientChannelState::Rejected, std::memory_order_release);
				return ClientEvent{.kind = ClientEvent::Kind::Rejected,
								   .channel = channel.kind,
								   .value = header.protocolVersion,
								   .welcome = WelcomeStatus::ProtocolMismatch,
								   .detail = "recorder protocol version " + std::to_string(header.protocolVersion)};
			}
			if (header.channel != ChannelKind::Connection ||
				header.messageType != (uint16_t)TransportMessage::Welcome) {
				throw DecodeError("expected Welcome as the first recorder record");
			}
			const Welcome welcome = reader.Read<Welcome>();
			reader.ExpectEnd();
			link.welcome.store(welcome.status, std::memory_order_relaxed);
			if (welcome.status != WelcomeStatus::Accepted) {
				link.state.store(ClientChannelState::Rejected, std::memory_order_release);
				return ClientEvent{.kind = ClientEvent::Kind::Rejected,
								   .channel = channel.kind,
								   .welcome = welcome.status,
								   .detail = welcome.recorderBuild.label.Str()};
			}
			link.connectionId.store(welcome.connectionId, std::memory_order_relaxed);
			ClientChannelState expected = ClientChannelState::AwaitingWelcome;
			(void)link.state.compare_exchange_strong(expected, ClientChannelState::Active, std::memory_order_acq_rel);
			return ClientEvent{
				.kind = ClientEvent::Kind::Welcomed, .channel = channel.kind, .value = welcome.connectionId};
		} catch (const DecodeError& e) {
			channel.receiveRejected.fetch_add(1, std::memory_order_relaxed);
			return ClientEvent{.kind = ClientEvent::Kind::ReceiveRejected, .channel = channel.kind, .detail = e.what()};
		}
	}

	/// Outbound channels: reads Welcome without blocking when it has arrived (one thread at a time).
	void PollWelcome(Channel_& channel, Link_& link)
	{
		if (link.polling.test_and_set(std::memory_order_acquire)) {
			return;
		}
		std::array<std::byte, kWelcomeBytes> buffer{};
		asio::socket_base::message_flags flags = 0;
		asio::error_code ec;
		const std::size_t n = link.socket.receive(asio::buffer(buffer), 0, flags, ec);
		std::optional<ClientEvent> event;
		if (!ec && n > 0) {
			channel.received.fetch_add(1, std::memory_order_relaxed);
			channel.receivedBytes.fetch_add(n, std::memory_order_relaxed);
			event = ApplyWelcome(channel, link, std::span<const std::byte>(buffer.data(), n));
		} else if (ec == asio::error::eof || (!ec && n == 0)) {
			event = MarkDisconnected(channel, link, ENOTCONN);
		}
		link.polling.clear(std::memory_order_release);
		if (event) {
			Emit(*event);
		}
	}

	/// Marks `link` dead after a non-retryable error; returns the event for the first caller only.
	[[nodiscard]] std::optional<ClientEvent> MarkDisconnected(Channel_& channel, Link_& link, const int err)
	{
		ClientChannelState state = link.state.load(std::memory_order_acquire);
		while (state == ClientChannelState::AwaitingWelcome || state == ClientChannelState::Active) {
			if (link.state.compare_exchange_weak(state, ClientChannelState::Disconnected, std::memory_order_acq_rel)) {
				channel.sendErrors.fetch_add(1, std::memory_order_relaxed);
				return ClientEvent{.kind = ClientEvent::Kind::Disconnected, .channel = channel.kind, .err = err};
			}
		}
		return std::nullopt;
	}

	/// Duplex receive loop on the I/O thread: Welcome first, then records to their handlers.
	void StartReceive(Channel_& channel, Link_& link)
	{
		link.socket.async_receive(
			asio::buffer(link.rx), 0, link.rxFlags, [this, &channel, &link](const asio::error_code& ec, std::size_t n) {
				if (ec == asio::error::operation_aborted) {
					return;
				}
				if (ec || n == 0) {
					if (const auto event = MarkDisconnected(channel, link, ec ? ec.value() : ENOTCONN)) {
						Emit(*event);
					}
					return;
				}
				channel.received.fetch_add(1, std::memory_order_relaxed);
				channel.receivedBytes.fetch_add(n, std::memory_order_relaxed);
				std::optional<ClientEvent> event;
				if ((link.rxFlags & MSG_TRUNC) != 0) {
					channel.receiveRejected.fetch_add(1, std::memory_order_relaxed);
					event = ClientEvent{.kind = ClientEvent::Kind::ReceiveRejected,
										.channel = channel.kind,
										.value = n,
										.detail = "truncated recorder record"};
				} else if (link.state.load(std::memory_order_acquire) == ClientChannelState::AwaitingWelcome) {
					event = ApplyWelcome(channel, link, std::span<const std::byte>(link.rx.data(), n));
				} else {
					event = DispatchRecord(channel, std::span<const std::byte>(link.rx.data(), n));
				}
				if (event) {
					Emit(*event);
				}
				const ClientChannelState state = link.state.load(std::memory_order_acquire);
				if (state == ClientChannelState::Active || state == ClientChannelState::AwaitingWelcome) {
					StartReceive(channel, link);
				}
			});
	}

	/// Validates one recorder record and invokes its registered handler; returns a ReceiveRejected event on failure.
	[[nodiscard]] std::optional<ClientEvent> DispatchRecord(Channel_& channel,
															const std::span<const std::byte> datagram)
	{
		const auto reject = [&](std::string reason) {
			channel.receiveRejected.fetch_add(1, std::memory_order_relaxed);
			return ClientEvent{.kind = ClientEvent::Kind::ReceiveRejected, .channel = channel.kind, .detail = reason};
		};
		PacketHeader header{};
		PacketReader reader(datagram);
		try {
			header = reader.Read<PacketHeader>();
		} catch (const DecodeError& e) {
			return reject(e.what());
		}
		if (header.magic != kPacketMagic || header.protocolVersion != kProtocolVersion ||
			header.channel != channel.kind) {
			return reject("bad framing for this channel");
		}
		RecordHandlerSlot_* slot = FindHandler(channel.kind, header.messageType);
		if (slot == nullptr || !slot->handler) {
			return reject("no handler for message type " + std::to_string(header.messageType));
		}
		try {
			slot->handler(header, reader);
			slot->handled.fetch_add(1, std::memory_order_relaxed);
		} catch (const std::exception& e) {
			slot->rejected.fetch_add(1, std::memory_order_relaxed);
			return reject(e.what());
		} catch (...) {
			slot->rejected.fetch_add(1, std::memory_order_relaxed);
			return reject("record handler failed");
		}
		return std::nullopt;
	}

	/// One non-blocking datagram send on `link` (EINTR retried); `fd` >= 0 rides along as SCM_RIGHTS.
	[[nodiscard]] asio::error_code SendDatagram(Link_& link, const std::span<const std::byte> datagram,
												const int fd = -1)
	{
		asio::error_code ec;
		std::size_t n = 0;
		if (fd < 0) {
			do {
				n = link.socket.send(asio::buffer(datagram.data(), datagram.size()), 0, ec);
			} while (ec == asio::error::interrupted);
		} else {
			iovec iov{.iov_base = const_cast<std::byte*>(datagram.data()), .iov_len = datagram.size()};
			alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int))> control{};
			msghdr message{};
			message.msg_iov = &iov;
			message.msg_iovlen = 1;
			message.msg_control = control.data();
			message.msg_controllen = control.size();
			cmsghdr* header = CMSG_FIRSTHDR(&message);
			header->cmsg_level = SOL_SOCKET;
			header->cmsg_type = SCM_RIGHTS;
			header->cmsg_len = CMSG_LEN(sizeof(int));
			std::memcpy(CMSG_DATA(header), &fd, sizeof(int));
			ssize_t sent = 0;
			do {
				sent = ::sendmsg(link.socket.native_handle(), &message, MSG_DONTWAIT | MSG_NOSIGNAL);
			} while (sent < 0 && errno == EINTR);
			if (sent < 0) {
				ec = asio::error_code(errno, asio::system_category());
			} else {
				n = (std::size_t)sent;
			}
		}
		if (!ec && n != datagram.size()) {
			ec = asio::error::message_size;
		}
		return ec;
	}

	/// Adds `records` to the pending loss of `messageType` on `channel`; emits DropsStarted on the first drop.
	void CountDrop(Channel_& channel, const uint16_t messageType, const uint32_t records)
	{
		channel.dropped.fetch_add(records, std::memory_order_relaxed);
		DropStream_* target = &channel.drops.back();
		for (DropStream_& stream : channel.drops) {
			uint16_t current = stream.messageType.load(std::memory_order_acquire);
			if (current == 0 && stream.messageType.compare_exchange_strong(current, messageType)) {
				current = messageType;
			}
			if (current == messageType) {
				target = &stream;
				break;
			}
		}
		if (target->messageType.load(std::memory_order_relaxed) == 0) {
			target->messageType.store(messageType, std::memory_order_relaxed);
		}
		target->pending.fetch_add(records, std::memory_order_relaxed);
		if (channel.pendingDrops.fetch_add(records, std::memory_order_relaxed) == 0) {
			Emit({.kind = ClientEvent::Kind::DropsStarted, .channel = channel.kind, .value = records});
		}
	}

	/// Sends pending drop reports; returns the first send error (the rest stays pending). Reports are unsequenced
	/// because they are retried. Retries wait for POLLOUT (the socket drained to a quarter of its buffer) so a
	/// retry storm does not flap between sends and drops while the recorder is slow.
	[[nodiscard]] asio::error_code FlushPending(Channel_& channel, Link_& link)
	{
		if (channel.pendingDrops.load(std::memory_order_relaxed) == 0) {
			return {};
		}
		// POLLERR / POLLHUP fall through so the send reports the real error.
		pollfd writable{.fd = link.socket.native_handle(), .events = POLLOUT, .revents = 0};
		int ready = 0;
		do {
			// A zero-timeout poll still fails with EINTR when a signal is pending and the socket is not writable.
			ready = poll(&writable, 1, 0);
		} while (ready < 0 && errno == EINTR);
		if (ready < 0) {
			return asio::error_code(errno, asio::system_category());
		}
		if ((writable.revents & (POLLOUT | POLLERR | POLLHUP)) == 0) {
			return asio::error::would_block;
		}
		for (DropStream_& stream : channel.drops) {
			if (stream.pending.load(std::memory_order_relaxed) == 0) {
				continue;
			}
			const uint64_t claimed = stream.pending.exchange(0, std::memory_order_acq_rel);
			if (claimed == 0) {
				continue;
			}
			const PacketHeader header{
				.channel = ChannelKind::Connection,
				.messageType = (uint16_t)TransportMessage::Dropped,
				.flags = kPacketFlagUnsequenced,
			};
			const DroppedReport report{.messageType = stream.messageType.load(std::memory_order_relaxed),
									   .count = claimed};
			std::array<std::byte, 128> bytes{};
			const std::size_t size = EncodePacket(bytes, header, report);
			const asio::error_code ec = SendDatagram(link, std::span<const std::byte>(bytes.data(), size));
			if (ec) {
				stream.pending.fetch_add(claimed, std::memory_order_relaxed);
				return ec;
			}
			channel.pendingDrops.fetch_sub(claimed, std::memory_order_relaxed);
			channel.sent.fetch_add(1, std::memory_order_relaxed);
			channel.sentBytes.fetch_add(size, std::memory_order_relaxed);
			channel.dropReports.fetch_add(1, std::memory_order_relaxed);
			channel.dropsReported.fetch_add(claimed, std::memory_order_relaxed);
			Emit({.kind = ClientEvent::Kind::DropsReported, .channel = channel.kind, .value = claimed});
		}
		return {};
	}

	/// State of `link` after an opportunistic Welcome poll on outbound channels.
	[[nodiscard]] ClientChannelState UsableState(Channel_& channel, Link_& link)
	{
		ClientChannelState state = link.state.load(std::memory_order_acquire);
		if (state == ClientChannelState::AwaitingWelcome && !channel.duplex) {
			PollWelcome(channel, link);
			state = link.state.load(std::memory_order_acquire);
		}
		return state;
	}

	/// Non-retryable failure on `link`. The recorder closes right after a rejecting Welcome, so a send can fail before
	/// that Welcome was read: outbound channels read it first and end Rejected rather than Disconnected.
	void Fail(Channel_& channel, Link_& link, const asio::error_code& ec)
	{
		if (!channel.duplex && link.state.load(std::memory_order_acquire) == ClientChannelState::AwaitingWelcome) {
			PollWelcome(channel, link);
		}
		if (const auto event = MarkDisconnected(channel, link, ec.value())) {
			Emit(*event);
		}
	}

	/// Classifies a failed send: backpressure drops (counted), anything else ends the link.
	[[nodiscard]] EmitResult HandleSendError(Channel_& channel, Link_& link, const asio::error_code& ec,
											 const uint16_t messageType, const uint32_t records)
	{
		if (IsBackpressure_(ec)) {
			CountDrop(channel, messageType, records);
			return EmitResult::Dropped;
		}
		Fail(channel, link, ec);
		return EmitResult::Unavailable;
	}
};

namespace {
void ForkPrepare_()
{
	gRuntimesMutex_.lock();
	if (gRuntimes_ != nullptr) {
		for (ForkQuiescable_* runtime : *gRuntimes_) {
			runtime->LockAll();
		}
	}
}

void ForkRelease_()
{
	if (gRuntimes_ != nullptr) {
		for (ForkQuiescable_* runtime : *gRuntimes_ | std::views::reverse) {
			runtime->UnlockAll();
		}
	}
	gRuntimesMutex_.unlock();
}

void ForkChild_()
{
	if (gRuntimes_ != nullptr) {
		for (ForkQuiescable_* runtime : *gRuntimes_) {
			runtime->CloseInheritedSockets();
		}
	}
	ForkRelease_();
}

/// Adds `runtime` to the fork-handler registry (handlers installed on first use).
void RegisterRuntime_(ForkQuiescable_* runtime)
{
	static const bool installed = pthread_atfork(&ForkPrepare_, &ForkRelease_, &ForkChild_) == 0;
	(void)installed;
	const std::lock_guard lock(gRuntimesMutex_);
	if (gRuntimes_ == nullptr) {
		// Leaked: fork handlers may run during static destruction.
		gRuntimes_ = new std::vector<ForkQuiescable_*>();
	}
	gRuntimes_->push_back(runtime);
}

void UnregisterRuntime_(ForkQuiescable_* runtime)
{
	const std::lock_guard lock(gRuntimesMutex_);
	if (gRuntimes_ != nullptr) {
		std::erase(*gRuntimes_, runtime);
	}
}
} // namespace

ClientRuntime::ClientRuntime(ClientConfig config, ClientEventSink events)
	: impl_(std::make_unique<Impl>(*this, std::move(config), std::move(events)))
{
	// The fork generation counter's own handler must be installed before any fork that could copy a connection.
	(void)sys::CurrentForkGeneration();
	RegisterRuntime_(impl_.get());
}

ClientRuntime::~ClientRuntime()
{
	UnregisterRuntime_(impl_.get());
	// Stop the current generation's I/O thread before any socket it touches is destroyed; sockets go before their
	// io_context.
	if (IoDomain_* current = impl_->domain.load(std::memory_order_acquire);
		current != nullptr && current->thread.joinable()) {
		current->guard.reset();
		current->io.stop();
		current->thread.join();
	}
	impl_->links.clear();
	impl_->domains.clear();
}

bool ClientRuntime::Configured() const { return !impl_->config.socketSpec.empty(); }

const ClientConfig& ClientRuntime::Config() const { return impl_->config; }

uint64_t ClientRuntime::InstanceId() { return impl_->InstanceIdFor(sys::CurrentForkGeneration()); }

RawEventPublisher& ClientRuntime::RawEvents() { return impl_->publisher; }

EmitResult ClientRuntime::SendImmediate(const ChannelKind kind, const uint16_t messageType,
										const std::span<std::byte> datagram, const uint32_t records)
{
	return SendImmediate_(kind, messageType, datagram, records, -1);
}

EmitResult ClientRuntime::SendImmediateWithFd(const ChannelKind kind, const uint16_t messageType,
											  const std::span<std::byte> datagram, const int fd)
{
	return fd < 0 ? EmitResult::Unavailable : SendImmediate_(kind, messageType, datagram, 1, fd);
}

EmitResult ClientRuntime::SendImmediate_(const ChannelKind kind, const uint16_t messageType,
										 const std::span<std::byte> datagram, const uint32_t records, const int fd)
{
	if (!Configured()) {
		return EmitResult::Unavailable;
	}
	Channel_& channel = impl_->ChannelFor(kind);
	Link_& link = impl_->AcquireLink(channel);
	const ClientChannelState state = impl_->UsableState(channel, link);
	if (state != ClientChannelState::Active && state != ClientChannelState::AwaitingWelcome) {
		return EmitResult::Unavailable;
	}
	// Stamped after AcquireLink so a forked child's first record follows its own Hello (the fork reset restarts
	// the counter). Every record dropped from here on leaves exactly one gap.
	const uint64_t sequence = channel.nextSequence.fetch_add(1, std::memory_order_relaxed);
	if (!StampPacketSequence(datagram, sequence)) {
		return EmitResult::Unavailable;
	}
	// Loss reports go first; when they hit backpressure this record would too.
	asio::error_code ec = impl_->FlushPending(channel, link);
	if (!ec) {
		ec = impl_->SendDatagram(link, datagram, fd);
	}
	if (!ec) {
		channel.sent.fetch_add(1, std::memory_order_relaxed);
		channel.sentBytes.fetch_add(datagram.size(), std::memory_order_relaxed);
		return EmitResult::Sent;
	}
	return impl_->HandleSendError(channel, link, ec, messageType, records);
}

void ClientRuntime::Flush(const ChannelKind kind)
{
	if (!Configured()) {
		return;
	}
	Channel_& channel = impl_->ChannelFor(kind);
	Link_* link = channel.link.load(std::memory_order_acquire);
	if (link == nullptr || link->generation != sys::CurrentForkGeneration()) {
		return;
	}
	const ClientChannelState state = impl_->UsableState(channel, *link);
	if (state != ClientChannelState::Active && state != ClientChannelState::AwaitingWelcome) {
		return;
	}
	if (const asio::error_code ec = impl_->FlushPending(channel, *link); ec && !IsBackpressure_(ec)) {
		impl_->Fail(channel, *link, ec);
	}
}

void ClientRuntime::SetRecordHandler(const ChannelKind kind, const uint16_t messageType, RecordHandler handler)
{
	const std::lock_guard lock(impl_->coldMutex);
	// Duplex changes how the link handles its first connection, so it must be set before the channel connects.
	assert(impl_->ChannelFor(kind).link.load(std::memory_order_acquire) == nullptr);
	impl_->ChannelFor(kind).duplex = true;
	if (RecordHandlerSlot_* existing = impl_->FindHandler(kind, messageType); existing != nullptr) {
		existing->handler = std::move(handler);
		return;
	}
	auto slot = std::make_unique<RecordHandlerSlot_>();
	slot->channel = kind;
	slot->messageType = messageType;
	slot->handler = std::move(handler);
	impl_->handlers.push_back(std::move(slot));
}

void ClientRuntime::Connect(const ChannelKind kind)
{
	if (Configured()) {
		(void)impl_->AcquireLink(impl_->ChannelFor(kind));
	}
}

ClientChannelState ClientRuntime::State(const ChannelKind kind)
{
	if (!Configured()) {
		return ClientChannelState::Disabled;
	}
	const Link_* link = impl_->ChannelFor(kind).link.load(std::memory_order_acquire);
	if (link == nullptr || link->generation != sys::CurrentForkGeneration()) {
		return ClientChannelState::Idle;
	}
	return link->state.load(std::memory_order_acquire);
}

ClientRuntimeStats ClientRuntime::Stats()
{
	const uint32_t generation = sys::CurrentForkGeneration();
	ClientRuntimeStats stats{
		.frameworkInstanceId = InstanceId(),
		.pid = (uint32_t)getpid(),
		.forkGeneration = generation,
		.api = impl_->config.api,
		.channels = {},
		.handlers = {},
	};
	if (const IoDomain_* current = impl_->domain.load(std::memory_order_acquire);
		current != nullptr && current->generation == generation) {
		stats.ioThread = current->state.load(std::memory_order_acquire);
	}
	for (Channel_& channel : impl_->channels) {
		const Link_* link = channel.link.load(std::memory_order_acquire);
		if (link == nullptr || link->generation != generation) {
			continue;
		}
		stats.channels.push_back(ClientChannelSnapshot{
			.channel = channel.kind,
			.state = link->state.load(std::memory_order_acquire),
			.lastWelcome = link->welcome.load(std::memory_order_relaxed),
			.duplex = (uint8_t)(channel.duplex ? 1 : 0),
			.connectionId = link->connectionId.load(std::memory_order_relaxed),
			.connectAttempts = channel.connectAttempts.load(std::memory_order_relaxed),
			.forkResets = channel.forkResets.load(std::memory_order_relaxed),
			.sent = channel.sent.load(std::memory_order_relaxed),
			.sentBytes = channel.sentBytes.load(std::memory_order_relaxed),
			.dropped = channel.dropped.load(std::memory_order_relaxed),
			.dropReports = channel.dropReports.load(std::memory_order_relaxed),
			.dropsReported = channel.dropsReported.load(std::memory_order_relaxed),
			.pendingDrops = channel.pendingDrops.load(std::memory_order_relaxed),
			.sendErrors = channel.sendErrors.load(std::memory_order_relaxed),
			.received = channel.received.load(std::memory_order_relaxed),
			.receivedBytes = channel.receivedBytes.load(std::memory_order_relaxed),
			.receiveRejected = channel.receiveRejected.load(std::memory_order_relaxed),
			.nextSequence = channel.nextSequence.load(std::memory_order_relaxed),
		});
	}
	for (const auto& slot : impl_->handlers) {
		stats.handlers.push_back(RecordHandlerSnapshot{
			.channel = slot->channel,
			.messageType = slot->messageType,
			.handled = slot->handled.load(std::memory_order_relaxed),
			.rejected = slot->rejected.load(std::memory_order_relaxed),
		});
	}
	return stats;
}
} // namespace pmon::lin::ipc
