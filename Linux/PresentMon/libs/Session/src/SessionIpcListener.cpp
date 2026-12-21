// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionIpcListener.h"

#include "RemoteControlServer.h"

namespace pmon::lin::ses {
SessionIpcListener::SessionIpcListener(const bool overlay)
{
	reactor_.AddHandler(frame_);
	if (overlay) {
		overlay_ = std::make_unique<ovl::OverlayRecorder>(reactor_);
		reactor_.AddHandler(overlay_->ChannelHandler());
	}
}

SessionIpcListener::~SessionIpcListener()
{
	remoteControl_.reset();
	reactor_.Stop();
}

void SessionIpcListener::EnableRemoteControl(RemotePolicy policy)
{
	inspection_ = std::make_unique<insp::InspectionChannelHandler>(reactor_);
	reactor_.AddHandler(*inspection_);
	remoteControl_ = std::make_unique<RemoteControlServer>(*this, *inspection_, policy);
}

void SessionIpcListener::Start()
{
	reactor_.Start();
	if (remoteControl_) {
		remoteControl_->Start();
	}
}

std::string SessionIpcListener::SocketSpec() const { return reactor_.SocketSpec(); }
} // namespace pmon::lin::ses
