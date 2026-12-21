// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/FrameworkConfig.h>

#include <Ipc/ClientRuntime.h>
#include <Ipc/RawEvent.h>
#include <Ipc/Wire.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pmon::lin::ipc {
class RawEventPublisher;
}

namespace pmon::lin::ifr {
/** One module-owned IPC channel of the process runtime: recorder-to-framework record handlers plus framework-to-recorder records. A thin
 * value view; every call forwards to the runtime's ipc::ClientRuntime (thread-safe, never blocks). Only the module
 * that owns the channel kind uses it. */
class ControlChannel
{
public:
	/// View of `kind` on `transport`.
	ControlChannel(ipc::ClientRuntime& transport, ipc::ChannelKind kind);

	/// Channel kind.
	[[nodiscard]] ipc::ChannelKind Kind() const { return kind_; }
	/// False when the process has no recorder socket configured (every call is then a no-op).
	[[nodiscard]] bool Configured() const;
	/// Registers `handler` for recorder records of `messageType`; before the channel is first used.
	void SetRecordHandler(uint16_t messageType, ipc::RecordHandler handler);
	/// Connects now when idle (duplex channels without outbound traffic).
	void Connect();
	/// Current connection state in this fork generation.
	[[nodiscard]] ipc::ClientChannelState State();
	/// Sends one encoded framework-to-recorder datagram (ImmediateLossy).
	ipc::EmitResult SendImmediate(uint16_t messageType, std::span<std::byte> datagram);
private:
	/// Process transport.
	ipc::ClientRuntime* transport_;
	/// Owned channel kind.
	ipc::ChannelKind kind_;
};

class InspectionPort;

/** Process services a injected framework module receives at composition: immutable config, the raw-event publisher (raw
 * measurements), its control channel, and the present-correlated inspection port. Modules never see other modules
 * or the transport itself. */
class ModuleServices
{
public:
	/// Services over `config`, `transport`, `inspection`, and the runtime's quiescing flag (all outlive this object).
	ModuleServices(const FrameworkConfig& config, ipc::ClientRuntime& transport, InspectionPort& inspection,
				   const std::atomic<bool>& quiescing);

	/// API of this injected framework.
	[[nodiscard]] ipc::GraphicsApi Api() const { return config_->api; }
	/// Immutable process settings.
	[[nodiscard]] const FrameworkConfig& Config() const { return *config_; }
	/// Typed raw-event publisher (channel and delivery come from RawEventTraits).
	[[nodiscard]] ipc::RawEventPublisher& RawEvents();
	/// Control channel of `kind` for the module that owns it.
	[[nodiscard]] ControlChannel Control(ipc::ChannelKind kind);
	/// State of `kind` (diagnostics, e.g. the first-present log).
	[[nodiscard]] ipc::ClientChannelState ChannelState(ipc::ChannelKind kind);
	/// Inspection requests armed at presents, and the answer path.
	[[nodiscard]] InspectionPort& Inspection() { return *inspection_; }
	/// True once the runtime quiesced for process exit: components stop publishing.
	[[nodiscard]] bool Quiescing() const { return quiescing_->load(std::memory_order_acquire); }
private:
	/// Process settings.
	const FrameworkConfig* config_;
	/// Process transport.
	ipc::ClientRuntime* transport_;
	/// Framework inspection port.
	InspectionPort* inspection_;
	/// Framework quiescing flag.
	const std::atomic<bool>* quiescing_;
};
} // namespace pmon::lin::ifr
