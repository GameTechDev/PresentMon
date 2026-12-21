// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <OverlayChannelClient.h>

#include <CommonUtilities/sys/ForkGeneration.h>

namespace pmon::lin::ovl {
using namespace util;

namespace {
[[nodiscard]] OverlayChannelStatus StatusFor_(const ipc::ClientChannelState state)
{
	switch (state) {
	case ipc::ClientChannelState::Disabled:
		return OverlayChannelStatus::Disabled;
	case ipc::ClientChannelState::Idle:
	case ipc::ClientChannelState::AwaitingWelcome:
		return OverlayChannelStatus::Pending;
	case ipc::ClientChannelState::Active:
		return OverlayChannelStatus::Connected;
	case ipc::ClientChannelState::Rejected:
	case ipc::ClientChannelState::ConnectFailed:
		return OverlayChannelStatus::Failed;
	case ipc::ClientChannelState::Disconnected:
		return OverlayChannelStatus::Closed;
	}
	return OverlayChannelStatus::Failed;
}
} // namespace

OverlayChannelClient::OverlayChannelClient(ifr::ControlChannel channel, SeriesStore& series)
	: channel_(channel)
	, series_(series)
	, generation_(sys::CurrentForkGeneration())
{
	if (!channel_.Configured()) {
		return;
	}
	channel_.SetRecordHandler(kOverlayControl, [this](const ipc::PacketHeader&, ipc::PacketReader& reader) {
		OverlayControl control = reader.Read<OverlayControl>();
		reader.ExpectEnd();
		const std::lock_guard lock(controlInbox_.mutex);
		controlInbox_.value = control;
		++controlInbox_.count;
	});
	channel_.SetRecordHandler(kOverlaySeriesSchema, [this](const ipc::PacketHeader&, ipc::PacketReader& reader) {
		const SeriesSchema schema = reader.Read<SeriesSchema>();
		reader.ExpectEnd();
		series_.ApplySchema(schema);
	});
	channel_.SetRecordHandler(kOverlaySeriesPoints, [this](const ipc::PacketHeader&, ipc::PacketReader& reader) {
		const SeriesPoints points = reader.Read<SeriesPoints>();
		reader.ExpectEnd();
		series_.ApplyPoints(points);
	});
	channel_.SetRecordHandler(kOverlaySeriesClear, [this](const ipc::PacketHeader&, ipc::PacketReader& reader) {
		const SeriesClear clear = reader.Read<SeriesClear>();
		reader.ExpectEnd();
		series_.ApplyClear(clear);
	});
	state_.status = OverlayChannelStatus::Pending;
	state_.transport = ipc::ClientChannelState::Idle;
}

void OverlayChannelClient::Connect()
{
	if (channel_.Configured()) {
		channel_.Connect();
	}
}

const OverlayChannelState& OverlayChannelClient::DrainLatest()
{
	if (!channel_.Configured()) {
		return state_;
	}
	if (const uint32_t generation = sys::CurrentForkGeneration(); generation != generation_) {
		// The child must not draw on the parent's targeting; it connects again as itself. Record counts carry over:
		// consumers compare them with what they already applied. Inbox payloads from the parent are discarded.
		generation_ = generation;
		{
			const std::lock_guard lock(controlInbox_.mutex);
			controlInbox_.value = {};
		}
		series_.Reset();
		seenControl_ = controlInbox_.count;
		state_ = OverlayChannelState{
			.controlCount = state_.controlCount,
			.forkResets = state_.forkResets + 1,
		};
	}
	channel_.Connect();
	ReadControl_();
	state_.transport = channel_.State();
	state_.status = StatusFor_(state_.transport);
	if (state_.status == OverlayChannelStatus::Failed || state_.status == OverlayChannelStatus::Closed) {
		state_.isPresenter = false;
	}
	return state_;
}

void OverlayChannelClient::ReadControl_()
{
	OverlayControl control{};
	uint64_t count = 0;
	{
		const std::lock_guard lock(controlInbox_.mutex);
		if (controlInbox_.count <= seenControl_) {
			return;
		}
		control = controlInbox_.value;
		count = controlInbox_.count;
		seenControl_ = count;
	}
	state_.isPresenter = control.isPresenter != 0;
	state_.visible = control.visible != 0;
	state_.controlCount = count;
}
} // namespace pmon::lin::ovl
