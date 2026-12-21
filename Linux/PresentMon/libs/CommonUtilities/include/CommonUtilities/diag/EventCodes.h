// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::util::diag {
// Stable event codes carried in the `event` field of structured (JSONL) logs and the text-mode
// ` [code ...]` suffix. Agents and scripts match on these; renaming one is a breaking change.

/// injected framework client connected to a recorder channel (fields: channel, spec, fd, fork_generation).
inline constexpr const char* kIpcConnect = "ipc.connect";
/// injected framework client failed to connect; the channel stays disabled until the next fork (fields: channel, spec,
/// errno).
inline constexpr const char* kIpcConnectFailed = "ipc.connect_failed";
/// injected framework client saw the peer go away; the channel stays disabled (fields: channel, errno).
inline constexpr const char* kIpcDisconnected = "ipc.disconnected";
/// injected framework client dropped immediate-lossy records because the socket was full (fields: channel, dropped).
inline constexpr const char* kIpcSendDropped = "ipc.send.dropped";
/// injected framework client delivered a Dropped record to the recorder (fields: channel, count).
inline constexpr const char* kIpcDropReported = "ipc.send.drop_reported";
/// injected framework client lifetime counters at teardown (fields: channel, sent, dropped, drops_reported, ...).
inline constexpr const char* kIpcClientStats = "ipc.client.stats";
/// injected framework client received an accepting Welcome (fields: channel, connection_id).
inline constexpr const char* kIpcWelcome = "ipc.welcome";
/// injected framework client was rejected by the recorder; the channel stays disabled (fields: channel, status,
/// recorder_build).
inline constexpr const char* kIpcRejected = "ipc.rejected";
/// injected framework client discarded an invalid recorder record on a duplex channel (fields: channel, reason).
inline constexpr const char* kIpcReceiveRejected = "ipc.receive.rejected";
/// Inherited connection reset in a forked child (fields: channel, pid, fork_generation).
inline constexpr const char* kFrameworkForkReset = "framework.fork.reset";
/// PMON_MODULES named a module this injected framework does not implement (fields: module, api).
inline constexpr const char* kFrameworkModuleUnimplemented = "framework.module.unimplemented";
/// injected framework runtime stopped component publishing for process exit (fields: reason).
inline constexpr const char* kFrameworkQuiesced = "framework.quiesced";

/// Vulkan core self-description at composition and per device (fields: adapters, hooks, intercepts).
inline constexpr const char* kFrameworkDescribe = "framework.describe";
/// A adapter hook threw; the core logged it and moved on (fields: adapter, hook, what).
inline constexpr const char* kAdapterException = "adapter.exception";
/// Core assigned a context id to a new device (fields: context_id, device_name, handle).
inline constexpr const char* kCtxObserved = "ctx.observed";
/// Device with this context id is being destroyed (fields: context_id, handle).
inline constexpr const char* kCtxDestroyed = "ctx.destroyed";
/// Core assigned a surface id to a new swapchain (fields: surface_id, context_id, width, height, format, ...).
inline constexpr const char* kSurfaceObserved = "surface.observed";
/// Swapchain with this surface id is being destroyed (fields: surface_id, presents, handle).
inline constexpr const char* kSurfaceDestroyed = "surface.destroyed";
/// One present of one surface; trace level only (fields: surface_id, serial, result).
inline constexpr const char* kPresentObserved = "present.observed";
/// A adapter edit changed (or matched) a downstream create/present structure (fields: adapter, kind, value, ...).
inline constexpr const char* kEditApplied = "edit.applied";
/// A adapter edit was refused (fields: adapter, kind, value, reason).
inline constexpr const char* kEditConflict = "edit.conflict";

/// Recorder listener accepted a client (fields: spec, fd, peer_pid).
inline constexpr const char* kIpcAccept = "ipc.accept";
/// Recorder listener rejected a peer whose SO_PEERCRED uid differs (fields: spec, peer_uid, peer_pid).
inline constexpr const char* kIpcPeerRejected = "ipc.peer.rejected";
/// Recorder accepted a Hello and routed the connection (fields: listener, connection_id, channel, api, pid,
/// fork_generation, framework_instance).
inline constexpr const char* kIpcHello = "ipc.hello";
/// Recorder rejected a Hello (fields: listener, connection_id, channel, pid, status, peer_build).
inline constexpr const char* kIpcHelloRejected = "ipc.hello.rejected";
/// Recorder closed a connection for a protocol violation (fields: listener, connection_id, channel, pid, reason).
inline constexpr const char* kIpcProtocolError = "ipc.protocol_error";
/// A recorder I/O handler threw outside datagram handling; the reactor keeps running (fields: listener, reason).
inline constexpr const char* kIpcHandlerFailed = "ipc.handler_failed";
/// Recorder connection closed (fields: listener, connection_id, channel, pid, reason, packets).
inline constexpr const char* kIpcClosed = "ipc.closed";
/// Recorder refused to send a record that exceeds the channel limit (fields: listener, connection_id, size).
inline constexpr const char* kIpcMalformed = "ipc.malformed";
/// Recorder received a Dropped record on the Frame channel (fields: pid, message_type, count, total).
inline constexpr const char* kIpcLayerDropped = "ipc.layer.dropped";
/// Recorder test knob is stalling capture ingest (fields: stall_ms).
inline constexpr const char* kIpcTestStall = "ipc.test.stall";

/// Recorder locked the presenter pid (fields: pid, mode).
inline constexpr const char* kPresenterLocked = "presenter.locked";
/// Recorder ignored a present from a denylisted process (fields: pid, comm).
inline constexpr const char* kPresenterDenylisted = "presenter.denylisted";
/// Recorder completed a capture segment (fields: segment, presenter, listener, Frame, and Overlay IPC counters).
inline constexpr const char* kSegmentIpc = "segment.ipc";

/// Recorder remote control listener is up (fields: spec).
inline constexpr const char* kRemoteControlListening = "remote.listening";
/// Recorder served a remote control request (fields: connection_id, pid, client, request_id).
inline constexpr const char* kRemoteControlRequest = "remote.request";
/// Recorder refused a remote control request (fields: connection_id, pid, client, reason).
inline constexpr const char* kRemoteControlRequestRejected = "remote.request.rejected";
/// Recorder finished a graphics-runtime snapshot (fields: request_id, pid, armed, surface_id, present_serial,
/// generation, ok, unavailable).
inline constexpr const char* kRemoteControlSnapshot = "remote.snapshot";
} // namespace pmon::lin::util::diag
