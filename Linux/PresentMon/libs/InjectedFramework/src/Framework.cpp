// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <InjectedFramework/Framework.h>

#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Log.h>

#include <Ipc/IpcSnapshot.h>
#include <Ipc/Wire.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>
#include <CommonUtilities/sys/ForkGeneration.h>

#include <cstdlib>
#include <cstring>
#include <utility>

namespace pmon::lin::ifr {
using namespace util;

namespace {
/// Drop transitions always logged before switching to every 64th (a stalled recorder produces one per send burst).
constexpr uint64_t kDropLogsAlways = 8;
/// Receive rejections logged before going silent.
constexpr uint64_t kReceiveRejectLogs = 4;

/// Framework quiesced at process exit (the first QuiesceAtExit caller).
std::atomic<Framework*> gExitRuntime_{nullptr};

/// atexit handler for QuiesceAtExit.
void QuiesceAtExit_()
{
	if (Framework* runtime = gExitRuntime_.load(std::memory_order_acquire); runtime != nullptr) {
		runtime->Quiesce();
	}
}
} // namespace

Framework::Framework(FrameworkConfig config)
	: config_(std::move(config))
	, client_(std::make_unique<ipc::ClientRuntime>(config_.ipc,
												   [this](const ipc::ClientEvent& event) { OnClientEvent_(event); }))
	, inspection_(*client_, config_.Requests(kInspectionModule) || config_.Requests(kInspectionComposedModule),
				  !config_.Requests(kInspectionModule) && config_.Requests(kInspectionComposedModule))
	, services_(config_, *client_, inspection_, quiescing_)
{}

Framework::~Framework()
{
	Framework* self = this;
	(void)gExitRuntime_.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
}

void Framework::Quiesce()
{
	if (quiescing_.exchange(true, std::memory_order_acq_rel)) {
		return;
	}
	client_->Flush(ipc::ChannelKind::Frame);
	LogEvent(log::Level::Debug, diag::kFrameworkQuiesced, diag::LogFields{}.Add("reason", "exit"),
			 "framework: component publishing stopped for process exit");
}

void Framework::QuiesceAtExit()
{
	Framework* expected = nullptr;
	if (gExitRuntime_.compare_exchange_strong(expected, this, std::memory_order_acq_rel)) {
		(void)std::atexit(&QuiesceAtExit_);
	}
}

void Framework::OnPresentStarting(const PresentStarting& present)
{
	if (quiescing_.load(std::memory_order_acquire)) {
		return;
	}
	inspection_.OnPresentStarting(present);
}

void Framework::OnContextTeardown(const ContextId context)
{
	if (!client_->Configured()) {
		return;
	}
	client_->Flush(ipc::ChannelKind::Frame);
	const ipc::ClientRuntimeStats snapshot = client_->Stats();
	for (const ipc::ClientChannelSnapshot& channel : snapshot.channels) {
		if (channel.channel != ipc::ChannelKind::Frame) {
			continue;
		}
		LogEvent(log::Level::Info, diag::kIpcClientStats,
				 diag::LogFields{}
					 .Add("channel", ipc::ChannelKindToken(channel.channel))
					 .Add("state", ipc::ClientChannelStateToken(channel.state))
					 .Add("sent", channel.sent)
					 .Add("dropped", channel.dropped)
					 .Add("drops_reported", channel.dropsReported)
					 .Add("drops_pending", channel.pendingDrops)
					 .Add("connect_attempts", channel.connectAttempts)
					 .Add("fork_resets", channel.forkResets),
				 "Frame channel counters at context {} teardown", context);
	}
}

void Framework::OnClientEvent_(const ipc::ClientEvent& event)
{
	using Kind = ipc::ClientEvent::Kind;
	const char* channel = ipc::ChannelKindToken(event.channel);
	switch (event.kind) {
	case Kind::Connected:
		LogEvent(log::Level::Info, diag::kIpcConnect,
				 diag::LogFields{}
					 .Add("channel", channel)
					 .Add("spec", config_.ipc.socketSpec)
					 .Add("fd", event.value)
					 .Add("fork_generation", sys::CurrentForkGeneration()),
				 "ipc: connected the {} channel to the recorder", channel);
		break;
	case Kind::ConnectFailed:
		LogEvent(log::Level::Warn, diag::kIpcConnectFailed,
				 diag::LogFields{}
					 .Add("channel", channel)
					 .Add("spec", config_.ipc.socketSpec)
					 .Add("errno", event.err)
					 .Add("error", std::strerror(event.err)),
				 "ipc: {} channel connect failed; disabled for this process", channel);
		break;
	case Kind::Welcomed:
		LogEvent(log::Level::Debug, diag::kIpcWelcome,
				 diag::LogFields{}.Add("channel", channel).Add("connection_id", event.value),
				 "ipc: recorder accepted the {} channel (connection {})", channel, event.value);
		break;
	case Kind::Rejected:
		LogEvent(log::Level::Warn, diag::kIpcRejected,
				 diag::LogFields{}
					 .Add("channel", channel)
					 .Add("status", ipc::WelcomeStatusToken(event.welcome))
					 .Add("recorder_build", event.detail)
					 .Add("framework_build", config_.ipc.build.label.Str()),
				 "ipc: recorder rejected the {} channel ({}); recorder build '{}', injected framework build '{}'",
				 channel, ipc::WelcomeStatusToken(event.welcome), event.detail, config_.ipc.build.label.Str());
		break;
	case Kind::Disconnected:
		LogEvent(
			log::Level::Warn, diag::kIpcDisconnected,
			diag::LogFields{}.Add("channel", channel).Add("errno", event.err).Add("error", std::strerror(event.err)),
			"ipc: recorder went away; {} channel disabled for this process", channel);
		break;
	case Kind::ForkReset:
		LogEvent(log::Level::Info, diag::kFrameworkForkReset,
				 diag::LogFields{}.Add("channel", channel).Add("fork_generation", event.value),
				 "ipc: inherited connections reset after fork");
		break;
	case Kind::DropsStarted:
	case Kind::DropsReported:
		{
			const uint64_t index = dropLogs_.fetch_add(1, std::memory_order_relaxed);
			if (index >= kDropLogsAlways && index % 64 != 0) {
				break;
			}
			if (event.kind == Kind::DropsStarted) {
				LogEvent(log::Level::Warn, diag::kIpcSendDropped,
						 diag::LogFields{}.Add("channel", channel).Add("pending", event.value),
						 "ipc: {} channel full; dropping events", channel);
			} else {
				LogEvent(log::Level::Info, diag::kIpcDropReported,
						 diag::LogFields{}.Add("channel", channel).Add("count", event.value),
						 "ipc: reported {} dropped {} event(s) to the recorder", event.value, channel);
			}
			break;
		}
	case Kind::ReceiveRejected:
		if (receiveRejectLogs_.fetch_add(1, std::memory_order_relaxed) < kReceiveRejectLogs) {
			LogEvent(log::Level::Warn, diag::kIpcReceiveRejected,
					 diag::LogFields{}.Add("channel", channel).Add("reason", event.detail),
					 "ipc: discarded a recorder record on the {} channel: {}", channel, event.detail);
		}
		break;
	}
}
} // namespace pmon::lin::ifr
