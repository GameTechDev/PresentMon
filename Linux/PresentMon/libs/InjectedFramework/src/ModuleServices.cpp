// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <InjectedFramework/ModuleServices.h>

#include <utility>

namespace pmon::lin::ifr {
ControlChannel::ControlChannel(ipc::ClientRuntime& transport, const ipc::ChannelKind kind)
	: transport_(&transport)
	, kind_(kind)
{}

bool ControlChannel::Configured() const { return transport_->Configured(); }

void ControlChannel::SetRecordHandler(const uint16_t messageType, ipc::RecordHandler handler)
{
	transport_->SetRecordHandler(kind_, messageType, std::move(handler));
}

void ControlChannel::Connect() { transport_->Connect(kind_); }

ipc::ClientChannelState ControlChannel::State() { return transport_->State(kind_); }

ipc::EmitResult ControlChannel::SendImmediate(const uint16_t messageType, const std::span<std::byte> datagram)
{
	return transport_->SendImmediate(kind_, messageType, datagram);
}

ModuleServices::ModuleServices(const FrameworkConfig& config, ipc::ClientRuntime& transport, InspectionPort& inspection,
							   const std::atomic<bool>& quiescing)
	: config_(&config)
	, transport_(&transport)
	, inspection_(&inspection)
	, quiescing_(&quiescing)
{}

ipc::RawEventPublisher& ModuleServices::RawEvents() { return transport_->RawEvents(); }

ControlChannel ModuleServices::Control(const ipc::ChannelKind kind) { return ControlChannel(*transport_, kind); }

ipc::ClientChannelState ModuleServices::ChannelState(const ipc::ChannelKind kind) { return transport_->State(kind); }
} // namespace pmon::lin::ifr
