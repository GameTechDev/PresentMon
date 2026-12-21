// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/IpcSnapshot.h>
#include <Ipc/OwnedFd.h>
#include <Ipc/PacketCodec.h>
#include <Ipc/RawEvent.h>
#include <Ipc/Wire.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

namespace pmon::lin::ipc {
/// Identity of one routed connection, as handed to its channel handler.
struct ConnectionInfo
{
	/// Recorder-assigned id (unique for the reactor's lifetime).
	uint64_t connectionId = 0;
	ChannelKind channel = ChannelKind::Connection;
	GraphicsApi api = GraphicsApi::Unknown;
	/// Process the connection belongs to: the SO_PEERCRED pid (recorder pid namespace), never the claim in Hello.
	uint32_t pid = 0;
	/// Pid from SO_PEERCRED.
	uint32_t peerPid = 0;
	/// Pid the client claimed in Hello (its own namespace; differs from `pid` inside a pid namespace, e.g.
	/// Flatpak, or for a forged Hello).
	uint32_t helloPid = 0;
	uint64_t frameworkInstanceId = 0;
	uint32_t forkGeneration = 0;
};

/** Channel-specific recorder logic behind one ChannelKind. The reactor owns every socket and calls these on its I/O
 * thread only, after Hello was accepted. Handlers must outlive the reactor's Stop(). */
class IChannelHandler
{
public:
	virtual ~IChannelHandler() = default;
	/// Channel kind this handler serves (one handler per kind and reactor).
	[[nodiscard]] virtual ChannelKind Kind() const = 0;
	/// A connection of this kind was accepted (Welcome already sent).
	virtual void OnConnected(const ConnectionInfo& connection) = 0;
	/// One channel record; the reader is positioned after the PacketHeader. Returns false for an unknown message
	/// type. Throws DecodeError for a malformed payload. Either closes the connection, as does trailing data.
	[[nodiscard]] virtual bool OnPacket(const ConnectionInfo& connection, const PacketHeader& header,
										PacketReader& reader) = 0;
	/// OnPacket for a record that carried one descriptor (SCM_RIGHTS, close-on-exec); the handler owns `fd` on every
	/// path. The default closes it and returns false (channels that take no descriptors).
	[[nodiscard]] virtual bool OnPacketWithFd(const ConnectionInfo& connection, const PacketHeader& header,
											  PacketReader& reader, OwnedFd fd);
	/// The peer reported loss on one of its streams (the reactor already counted it).
	virtual void OnDropped(const ConnectionInfo& connection, const DroppedReport& report);
	/// The connection closed (peer gone, protocol error, CloseConnection, or Stop).
	virtual void OnDisconnected(const ConnectionInfo& connection) = 0;
};

/// Builds one datagram given the packet sequence the reactor assigns when the send starts.
using PacketEncoder = std::function<std::vector<std::byte>(uint64_t sequence)>;

/// Encoder for one `payload` record of `messageType` on `channel`.
template <class T>
[[nodiscard]] PacketEncoder MakePacketEncoder(const ChannelKind channel, const uint16_t messageType, T payload)
{
	return [channel, messageType, payload = std::move(payload)](const uint64_t sequence) {
		return EncodePacketToVector(PacketHeader{.channel = channel, .messageType = messageType, .sequence = sequence},
									payload);
	};
}

/// Listener settings.
struct RecorderReactorOptions
{
	/// Listener name in logs and snapshots (`capture`, `remote`).
	std::string name = "capture";
	/// Abstract socket name prefix; the spec becomes `@<prefix><pid>/<salt>`.
	std::string socketPrefix = kIpcSocketPrefix;
	/// Peer uid accepted by the SO_PEERCRED check; empty means this process's real uid.
	std::optional<uint32_t> allowedUid;
	/// Closed connections kept for snapshots.
	std::size_t closedHistory = 64;
	/// Queued sends per connection before PostQueued refuses more.
	std::size_t maxQueuedSends = 1024;
	/// Build identity Hello must match (tests may override).
	BuildIdentity build = LocalBuildIdentity();
};

/// Records of one declared message type that no live handler took.
struct UndeliveredTypeCount
{
	/// Message type the records carried.
	uint16_t messageType = 0;
	/// Records of the type dropped for lack of a live handler.
	uint64_t records = 0;
};

/** Raw-event decoder table of one channel handler: maps message types to typed handlers so the handler never
 * touches serialization. `Dispatch` decodes RawEventHeader and the registered payload (each record of a batch).
 * Register and Unregister are thread-safe and may run while the I/O thread dispatches. Dispatch holds the table
 * shared for the whole packet, so a handler must not call Unregister on its own dispatcher. */
class RawEventDispatcher
{
public:
	RawEventDispatcher() = default;
	RawEventDispatcher(const RawEventDispatcher&) = delete;
	RawEventDispatcher& operator=(const RawEventDispatcher&) = delete;

	/// Registers `handler` for every record of `T` (`RawEventTraits<T>::messageType`) and returns the token that
	/// Unregister takes. Dispatch runs the first live handler registered for a message type.
	template <class T>
	uint64_t Register(std::function<void(const ConnectionInfo&, const RawEventHeader&, const T&)> handler)
	{
		const std::unique_lock lock(mutex_);
		const uint64_t token = nextToken_++;
		handlers_.push_back({
			.token = token,
			.messageType = RawEventTraits<T>::messageType,
			.decode = [handler =
						   std::move(handler)](const ConnectionInfo& connection, const RawEventHeader& header,
											   PacketReader& reader) { handler(connection, header, reader.Read<T>()); },
			.undelivered = nullptr,
		});
		return token;
	}
	/// Declares `T` without a handler: records of `T` that no live handler takes are decoded, counted by
	/// UndeliveredRecords, and dropped. A channel uses this so a module's records do not close the connection before
	/// the module's consumer binds. Idempotent per message type; a live handler always takes precedence.
	template <class T>
	void Declare()
	{
		const std::unique_lock lock(mutex_);
		const uint16_t messageType = RawEventTraits<T>::messageType;
		for (const Entry_& entry : handlers_) {
			if (entry.declared && entry.messageType == messageType) {
				return;
			}
		}
		handlers_.push_back({
			.token = nextToken_++,
			.messageType = messageType,
			.decode = [](const ConnectionInfo&, const RawEventHeader&,
						 PacketReader& reader) { (void)reader.Read<T>(); },
			.declared = true,
			.undelivered = std::make_shared<std::atomic<uint64_t>>(0),
		});
	}
	/// Removes the handler registered under `token` (unknown tokens are ignored). Returns after any Dispatch that
	/// is running the handler has finished.
	void Unregister(uint64_t token);
	/// Decodes every record of the packet and invokes the live handler for its message type, or drops the records of
	/// a declared type with no live handler. Returns false for an undeclared message type. Throws DecodeError for
	/// malformed records.
	[[nodiscard]] bool Dispatch(const ConnectionInfo& connection, const PacketHeader& header,
								PacketReader& reader) const;
	/// Number of records of declared types that were dropped because no live handler took them.
	[[nodiscard]] uint64_t UndeliveredRecords() const { return undelivered_.load(std::memory_order_relaxed); }
	/// Drops per declared message type, in declaration order. Every declared type appears, with 0 when none dropped.
	[[nodiscard]] std::vector<UndeliveredTypeCount> UndeliveredByType() const;
private:
	/// One registered payload type (a live handler, or a declaration that only drops).
	struct Entry_
	{
		/// Token Register or Declare returned for this entry.
		uint64_t token = 0;
		/// Message type it decodes.
		uint16_t messageType = 0;
		/// Decodes one payload after its RawEventHeader and invokes the typed handler (or discards it).
		std::function<void(const ConnectionInfo&, const RawEventHeader&, PacketReader&)> decode;
		/// True for a Declare entry, which has no handler: its records are counted as undelivered.
		bool declared = false;
		/// Records this declaration dropped (null for a live handler). Shared so the entry can move within handlers_.
		std::shared_ptr<std::atomic<uint64_t>> undelivered;
	};
	/// Guards `handlers_` and `nextToken_`: Register, Declare and Unregister take it exclusively, Dispatch shares it.
	mutable std::shared_mutex mutex_;
	/// Registered types (a handful; linear lookup).
	std::vector<Entry_> handlers_;
	/// Token given to the next Register or Declare (never zero).
	uint64_t nextToken_ = 1;
	/// Records of declared types dropped for lack of a live handler (atomic: Dispatch runs under the shared lock).
	mutable std::atomic<uint64_t> undelivered_{0};
};

/** Recorder side of the shared IPC: one abstract `SOCK_SEQPACKET` listener, one standalone-Asio I/O thread with
 * asynchronous accept and receive, the Hello/Welcome handshake, framing validation, and routing of each accepted
 * connection to the IChannelHandler of its kind. Per connection it keeps one serialized asynchronous send over a
 * bounded ordered queue. Every protocol violation closes the connection and is counted; the first rejection of each
 * kind is logged at warn. Thread-safe API; handlers run on the I/O thread. */
class RecorderReactor
{
public:
	/// Creates a stopped reactor.
	explicit RecorderReactor(RecorderReactorOptions options = {});
	/// Stops the reactor.
	~RecorderReactor();
	RecorderReactor(const RecorderReactor&) = delete;
	RecorderReactor& operator=(const RecorderReactor&) = delete;

	/// Registers the handler for its channel kind; only before Start.
	void AddHandler(IChannelHandler& handler);
	/// Binds the listener and starts the I/O thread; throws std::system_error when the socket cannot be bound.
	void Start();
	/// Closes every connection (handlers see OnDisconnected), stops and joins the I/O thread; idempotent.
	void Stop();
	/// Abstract socket spec clients connect to (empty before Start).
	[[nodiscard]] std::string SocketSpec() const;
	/// True between Start and Stop.
	[[nodiscard]] bool Running() const;

	/// Appends `encoder` to the connection's bounded send queue; returns false (and counts a dropped send) when
	/// the queue is full or the reactor is stopped.
	bool PostQueued(uint64_t connectionId, PacketEncoder encoder);
	/// Closes `connectionId` with `reason` (asynchronously, on the I/O thread).
	void CloseConnection(uint64_t connectionId, std::string reason);

	/// Listener counters plus open and recently closed connections; safe from any thread.
	[[nodiscard]] RecorderReactorSnapshot Snapshot() const;
	/// Restarts the unread-backlog peak of every connection and channel total at its current backlog; counters
	/// are untouched.
	void ResetQueuedBytePeaks();
private:
	struct Impl;
	/// Asio state, connection table, handlers, counters.
	std::shared_ptr<Impl> impl_;
};
} // namespace pmon::lin::ipc
