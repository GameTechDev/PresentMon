// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/Wire.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::ipc {
/// Connection state of one injected framework client channel.
enum class ClientChannelState : uint8_t
{
	/// IPC not configured (no PMON_IPC_SOCKET).
	Disabled = 0,
	/// Configured; not connected yet in this fork generation (connects on first use).
	Idle = 1,
	/// Connected and Hello sent; Welcome not seen yet (records are already accepted by the recorder).
	AwaitingWelcome = 2,
	/// Welcome accepted.
	Active = 3,
	/// Recorder rejected the Hello (see lastWelcome); stays unavailable until the next fork.
	Rejected = 4,
	/// Connect failed; stays unavailable until the next fork.
	ConnectFailed = 5,
	/// Recorder went away; stays unavailable until the next fork.
	Disconnected = 6,
};

/// Stable lowercase token for a ClientChannelState.
[[nodiscard]] const char* ClientChannelStateToken(ClientChannelState state);

/// injected framework-side counters of one channel.
struct ClientChannelSnapshot
{
	ChannelKind channel = ChannelKind::Connection;
	ClientChannelState state = ClientChannelState::Disabled;
	/// Last Welcome status seen (Accepted until a rejection).
	WelcomeStatus lastWelcome = WelcomeStatus::Accepted;
	/// 1 when the channel receives recorder records (has record handlers and uses the I/O thread).
	uint8_t duplex = 0;
	/// Recorder connection id from Welcome (0 before it).
	uint64_t connectionId = 0;
	uint32_t connectAttempts = 0;
	uint32_t forkResets = 0;
	/// Datagrams and bytes queued on the socket.
	uint64_t sent = 0;
	uint64_t sentBytes = 0;
	/// Records dropped because the socket was full.
	uint64_t dropped = 0;
	/// Dropped records delivered to the recorder, and the loss they carried.
	uint64_t dropReports = 0;
	uint64_t dropsReported = 0;
	/// Loss not yet reported.
	uint64_t pendingDrops = 0;
	/// Non-retryable send failures.
	uint64_t sendErrors = 0;
	/// Recorder records received (duplex channels), their bytes, and the ones that failed validation.
	uint64_t received = 0;
	uint64_t receivedBytes = 0;
	uint64_t receiveRejected = 0;
	/// Next packet sequence (packets assigned so far).
	uint64_t nextSequence = 0;
};

/// Counters for one recorder-to-framework record handler on a duplex channel.
struct RecordHandlerSnapshot
{
	ChannelKind channel = ChannelKind::Connection;
	uint16_t messageType = 0;
	/// Records delivered to the handler.
	uint64_t handled = 0;
	/// Records rejected because the handler threw (decode or other).
	uint64_t rejected = 0;
};

/// State of the injected framework's lazy I/O thread.
enum class IoThreadState : uint8_t
{
	/// Never started (measurement-only injected frameworks never start it).
	NotStarted = 0,
	Running = 1,
	Stopped = 2,
};

/// Stable lowercase token for an IoThreadState.
[[nodiscard]] const char* IoThreadStateToken(IoThreadState state);

/// In-process injected framework IPC counters used for teardown logging and transport tests.
struct ClientRuntimeStats
{
	uint64_t frameworkInstanceId = 0;
	uint32_t pid = 0;
	uint32_t forkGeneration = 0;
	GraphicsApi api = GraphicsApi::Unknown;
	IoThreadState ioThread = IoThreadState::NotStarted;
	std::vector<ClientChannelSnapshot> channels;
	std::vector<RecordHandlerSnapshot> handlers;
};

/// Lifecycle of one recorder-side connection.
enum class RecorderConnectionState : uint8_t
{
	/// Accepted; waiting for Hello.
	AwaitingHello = 0,
	/// Hello accepted and routed to its channel handler.
	Active = 1,
	/// Hello rejected (Welcome carried the reason); closed.
	Rejected = 2,
	/// Closed by the peer, a protocol error, or shutdown.
	Closed = 3,
};

/// Stable lowercase token for a RecorderConnectionState.
[[nodiscard]] const char* RecorderConnectionStateToken(RecorderConnectionState state);

/// Recorder-side view of one connection (open or recently closed).
struct RecorderConnectionSnapshot
{
	uint64_t connectionId = 0;
	RecorderConnectionState state = RecorderConnectionState::AwaitingHello;
	/// Unknown before Hello.
	ChannelKind channel = ChannelKind::Connection;
	GraphicsApi api = GraphicsApi::Unknown;
	/// Connection pid (SO_PEERCRED after Hello), SO_PEERCRED pid, and the pid claimed in Hello (differs inside a
	/// pid namespace or for a forged Hello).
	uint32_t pid = 0;
	uint32_t peerPid = 0;
	uint32_t helloPid = 0;
	uint64_t frameworkInstanceId = 0;
	uint32_t forkGeneration = 0;
	/// Welcome sent (Accepted, or the rejection reason).
	std::optional<WelcomeStatus> welcome;
	/// Peer build label from Hello.
	std::string peerBuild;
	/// Why the connection closed (empty while open).
	std::string closeReason;
	int64_t acceptedNs = 0;
	int64_t closedNs = 0;
	uint64_t packetsReceived = 0;
	uint64_t bytesReceived = 0;
	/// Receive-sequence anomalies over sequenced (data) packets: sequence numbers never received (sender-side
	/// drops; a late arrival fills its hole) and non-increasing arrivals (concurrent senders on the injected framework side).
	uint64_t sequenceGaps = 0;
	uint64_t sequenceReordered = 0;
	/// Loss the peer reported through Dropped records.
	uint64_t dropReports = 0;
	uint64_t droppedReported = 0;
	uint64_t packetsSent = 0;
	uint64_t bytesSent = 0;
	/// Queued sends dropped on overflow.
	uint64_t sendsDropped = 0;
	/// Bytes waiting unread in the socket at the last sample, and the peak since the last peak reset (since accept
	/// when never reset).
	uint64_t queuedBytes = 0;
	uint64_t maxQueuedBytes = 0;
};

/// Eviction-proof aggregate counters for one recorder channel.
struct RecorderChannelTotals
{
	/// Receive-sequence gaps observed across every connection of the channel.
	uint64_t sequenceGaps = 0;
	/// Queued sends dropped across every connection of the channel.
	uint64_t sendsDropped = 0;
	/// Largest unread socket backlog sampled since the most recent peak reset.
	uint64_t maxQueuedBytes = 0;
};

/// Recorder-side counters of one listener.
struct RecorderReactorSnapshot
{
	/// Listener name (`capture`, `remote`) and abstract socket spec.
	std::string name;
	std::string socketSpec;
	bool running = false;
	uint64_t accepted = 0;
	uint64_t peerRejected = 0;
	/// Hellos rejected per reason.
	uint64_t rejectedProtocol = 0;
	uint64_t rejectedBuild = 0;
	uint64_t rejectedChannel = 0;
	/// Connections closed for a protocol violation: non-Hello first record, bad framing or magic, unknown
	/// message, oversized or truncated datagram, trailing bytes, wrong channel.
	uint64_t protocolErrors = 0;
	uint64_t unknownMessages = 0;
	uint64_t malformed = 0;
	uint64_t oversized = 0;
	/// Number of connections currently open.
	uint64_t openConnections = 0;
	/// Open connections, then the most recent closed ones (bounded history), in accept order.
	std::vector<RecorderConnectionSnapshot> connections;
	/// Frame-channel totals that survive eviction from `connections`.
	RecorderChannelTotals frame;
	/// Overlay-channel totals that survive eviction from `connections`.
	RecorderChannelTotals overlay;
};
} // namespace pmon::lin::ipc
