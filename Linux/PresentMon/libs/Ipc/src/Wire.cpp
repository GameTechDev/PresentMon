// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/Inspection.h>
#include <Ipc/IpcSnapshot.h>
#include <Ipc/RawEvent.h>
#include <Ipc/Wire.h>

#include <CommonUtilities/Version.h>

#include <format>
#include <string>

namespace pmon::lin::ipc {
using namespace util;

bool IsKnownChannelKind(const ChannelKind channel)
{
	switch (channel) {
	case ChannelKind::Connection:
	case ChannelKind::Frame:
	case ChannelKind::Work:
	case ChannelKind::Trace:
	case ChannelKind::Overlay:
	case ChannelKind::RemoteControl:
	case ChannelKind::Inspection:
		return true;
	}
	return false;
}

const char* ChannelKindToken(const ChannelKind channel)
{
	switch (channel) {
	case ChannelKind::Connection:
		return "connection";
	case ChannelKind::Frame:
		return "frame";
	case ChannelKind::Work:
		return "work";
	case ChannelKind::Trace:
		return "trace";
	case ChannelKind::Overlay:
		return "overlay";
	case ChannelKind::RemoteControl:
		return "remote";
	case ChannelKind::Inspection:
		return "inspection";
	}
	return "unknown";
}

const char* InspectSectionToken(const InspectSection section)
{
	switch (section) {
	case InspectSection::UiTree:
		return "ui_tree";
	case InspectSection::Metrics:
		return "metrics";
	case InspectSection::SurfaceSwapchain:
		return "swapchain";
	case InspectSection::SurfaceOverlay:
		return "overlay";
	case InspectSection::SurfaceComposed:
		return "composed";
	}
	return "unknown";
}

const char* GraphicsApiToken(const GraphicsApi api)
{
	switch (api) {
	case GraphicsApi::Vulkan:
		return "vulkan";
	case GraphicsApi::OpenGl:
		return "opengl";
	case GraphicsApi::Unknown:
		break;
	}
	return "unknown";
}

const char* WelcomeStatusToken(const WelcomeStatus status)
{
	switch (status) {
	case WelcomeStatus::Accepted:
		return "accepted";
	case WelcomeStatus::ProtocolMismatch:
		return "protocol_mismatch";
	case WelcomeStatus::BuildMismatch:
		return "build_mismatch";
	case WelcomeStatus::UnknownChannel:
		return "unknown_channel";
	}
	return "unknown";
}

const char* EmitResultToken(const EmitResult result)
{
	switch (result) {
	case EmitResult::Sent:
		return "sent";
	case EmitResult::Batched:
		return "batched";
	case EmitResult::Dropped:
		return "dropped";
	case EmitResult::Unavailable:
		return "unavailable";
	}
	return "unknown";
}

const char* ClientChannelStateToken(const ClientChannelState state)
{
	switch (state) {
	case ClientChannelState::Disabled:
		return "disabled";
	case ClientChannelState::Idle:
		return "idle";
	case ClientChannelState::AwaitingWelcome:
		return "awaiting_welcome";
	case ClientChannelState::Active:
		return "active";
	case ClientChannelState::Rejected:
		return "rejected";
	case ClientChannelState::ConnectFailed:
		return "connect_failed";
	case ClientChannelState::Disconnected:
		return "disconnected";
	}
	return "unknown";
}

const char* IoThreadStateToken(const IoThreadState state)
{
	switch (state) {
	case IoThreadState::NotStarted:
		return "not_started";
	case IoThreadState::Running:
		return "running";
	case IoThreadState::Stopped:
		return "stopped";
	}
	return "unknown";
}

const char* RecorderConnectionStateToken(const RecorderConnectionState state)
{
	switch (state) {
	case RecorderConnectionState::AwaitingHello:
		return "awaiting_hello";
	case RecorderConnectionState::Active:
		return "active";
	case RecorderConnectionState::Rejected:
		return "rejected";
	case RecorderConnectionState::Closed:
		return "closed";
	}
	return "unknown";
}

BuildIdentity LocalBuildIdentity(const std::string& testSalt)
{
	// Everything that distinguishes two builds of the tree: version, commit, dirty flag, and the configure-time
	// timestamp (a dirty tree reconfigured later is a different build).
	std::string text =
		std::format("{} {}{} {}", kPresentMonVersionFull, kPresentMonGitSha,
					std::string(kPresentMonGitDirty) == "yes" ? "-dirty" : "", kPresentMonBuildTimestampUtc);
	if (!testSalt.empty()) {
		text += " salt=" + testSalt;
	}
	// FNV-1a 64.
	uint64_t hash = 14695981039346656037ull;
	for (const char c : text) {
		hash ^= (uint8_t)c;
		hash *= 1099511628211ull;
	}
	return BuildIdentity{.hash = hash, .label = BoundedString<96>(text)};
}
} // namespace pmon::lin::ipc
