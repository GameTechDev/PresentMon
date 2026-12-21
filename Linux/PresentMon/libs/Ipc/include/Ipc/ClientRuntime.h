// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/IpcSnapshot.h>
#include <Ipc/PacketCodec.h>
#include <Ipc/RawEvent.h>
#include <Ipc/Wire.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace pmon::lin::ipc {
class RawEventPublisher;

/// Process-wide injected framework transport settings.
struct ClientConfig
{
	/// Recorder listener spec (PMON_IPC_SOCKET); empty disables every channel.
	std::string socketSpec;
	/// Graphics API reported in Hello and raw-event headers.
	GraphicsApi api = GraphicsApi::Unknown;
	/// Build identity reported in Hello.
	BuildIdentity build = LocalBuildIdentity();
};

/// Cold-path transition of one client channel, reported to the runtime owner (never for a steady-state send).
struct ClientEvent
{
	enum class Kind : uint8_t
	{
		/// Connected and Hello sent; `value` is the fd.
		Connected,
		/// Connect failed; the channel stays unavailable until the next fork. `err` is errno.
		ConnectFailed,
		/// Welcome accepted; `value` is the recorder connection id.
		Welcomed,
		/// Welcome rejected (`welcome` holds the reason, `detail` the recorder build); unavailable until the next fork.
		Rejected,
		/// The recorder went away; unavailable until the next fork. `err` is errno.
		Disconnected,
		/// First use in a forked child: inherited connections were closed. `value` is the fork generation.
		ForkReset,
		/// First drop after successful sends; `value` is the loss pending report.
		DropsStarted,
		/// A Dropped record reached the recorder; `value` is the loss it carried.
		DropsReported,
		/// A recorder record failed validation and was discarded; `detail` says why.
		ReceiveRejected,
	};
	/// What happened.
	Kind kind = Kind::Connected;
	/// Channel it happened on.
	ChannelKind channel = ChannelKind::Connection;
	/// Kind-specific value (see Kind).
	uint64_t value = 0;
	/// errno for failures, else 0.
	int err = 0;
	/// Welcome status for Rejected.
	WelcomeStatus welcome = WelcomeStatus::Accepted;
	/// Kind-specific text (recorder build label for Rejected, reason for ReceiveRejected).
	std::string detail{};
};

/// Receives ClientEvents on the thread that caused them (an application thread or the I/O thread); must not block.
using ClientEventSink = std::function<void(const ClientEvent&)>;

/// Invoked on the injected framework I/O thread for one recorder record after framing validation. `reader` is positioned after the
/// PacketHeader. Must do data work only: no graphics API calls, no module hooks, no blocking. Short locks are allowed.
/// Decode exceptions thrown from the handler are caught at the boundary and counted as a rejected receive.
using RecordHandler = std::function<void(const PacketHeader&, PacketReader&)>;

/** injected framework side of the shared IPC: one lazily connected `SOCK_SEQPACKET` connection per channel kind to the recorder
 * listener named by `ClientConfig::socketSpec`.
 *
 * - Sends never block: application threads send synchronously with `MSG_DONTWAIT | MSG_NOSIGNAL`; a full socket
 *   drops the record and counts it per stream, and a Dropped record reports the loss once the socket accepts data.
 * - Each connection starts with Hello; the Welcome answer is read opportunistically on the next sends (outbound
 *   channels) or by the I/O thread (duplex channels). A rejection disables the channel and is reported once.
 * - Connect, rejection, and peer loss are final for a fork generation (no retry storms on every frame).
 * - Fork-aware: the first use in a child closes the inherited connections and connects again with the child pid.
 *   The parent's I/O objects are abandoned in the child, never destroyed (their state may be mid-operation).
 * - A lazy I/O thread runs only when a channel has record handlers (recorder-to-framework traffic such as overlay control);
 *   it validates recorder records and dispatches them to registered handlers in arrival order. Handlers never call
 *   graphics APIs or block.
 * - Never logs: transitions go to the event sink so the owner chooses the logger.
 *
 * Thread-safe. In the injected framework the runtime is intentionally leaked (like the core state), so the I/O thread never
 * observes destroyed handlers during process exit; the destructor (tests) stops and joins the thread. */
class ClientRuntime
{
public:
	/// Creates a disconnected runtime; nothing connects until the first send or Connect().
	explicit ClientRuntime(ClientConfig config, ClientEventSink events = {});
	~ClientRuntime();
	ClientRuntime(const ClientRuntime&) = delete;
	ClientRuntime& operator=(const ClientRuntime&) = delete;

	/// False when no socket spec was configured.
	[[nodiscard]] bool Configured() const;
	/// Settings from construction.
	[[nodiscard]] const ClientConfig& Config() const;
	/// injected framework instance id of the current process image (re-rolled in a forked child).
	[[nodiscard]] uint64_t InstanceId();
	/// The raw-event publisher bound to this runtime.
	[[nodiscard]] RawEventPublisher& RawEvents();

	/// Sends one encoded datagram carrying `records` events on `channel` (ImmediateLossy); `messageType` keys the
	/// loss accounting. Stamps the channel's next packet sequence into `datagram` first (a dropped send leaves a
	/// gap the recorder can see). Pending drop reports on the channel go first.
	EmitResult SendImmediate(ChannelKind channel, uint16_t messageType, std::span<std::byte> datagram,
							 uint32_t records = 1);
	/// SendImmediate of one record that carries `fd` as SCM_RIGHTS (the kernel duplicates it into the recorder; the
	/// caller still owns and closes `fd`). Unavailable for a negative `fd`.
	EmitResult SendImmediateWithFd(ChannelKind channel, uint16_t messageType, std::span<std::byte> datagram, int fd);
	/// Delivers pending drop reports on `channel` now (e.g. at teardown).
	void Flush(ChannelKind channel);

	/// Registers `handler` for recorder records of `messageType` on `channel`.
	/// Marks the channel duplex and starts the I/O thread on first connect. Must be called before the channel is
	/// first used. Replaces an existing handler for the same (channel, messageType).
	void SetRecordHandler(ChannelKind channel, uint16_t messageType, RecordHandler handler);
	/// Connects `channel` now when it is idle (duplex channels without outbound traffic).
	void Connect(ChannelKind channel);
	/// Current state of `channel` in this fork generation.
	[[nodiscard]] ClientChannelState State(ChannelKind channel);

	/// Current counters of every channel.
	[[nodiscard]] ClientRuntimeStats Stats();
private:
	/// Shared body of SendImmediate and SendImmediateWithFd (`fd` -1: no descriptor).
	EmitResult SendImmediate_(ChannelKind channel, uint16_t messageType, std::span<std::byte> datagram,
							  uint32_t records, int fd);

	struct Impl;
	/// Channel table, I/O domain, publisher, counters.
	std::unique_ptr<Impl> impl_;
};
} // namespace pmon::lin::ipc
