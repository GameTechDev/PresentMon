// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/Present/FrameChannelHandler.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/RecorderLogEvent.h>
#include <Ipc/RecordDeclaration.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <string>
#include <thread>
#include <utility>

namespace pmon::lin::msr::present {
using namespace util;
using log::Level;

namespace {
/// Drop reports always logged before switching to every 64th.
constexpr uint64_t kDropReportLogsAlways = 8;
} // namespace

FrameChannelHandler::FrameChannelHandler(const int testStallMs)
	: testStallMs_(testStallMs)
{
	dispatcher_.Register<ContextObserved>(
		[this](const ipc::ConnectionInfo& connection, const ipc::RawEventHeader&, const ContextObserved& context) {
			HandleContextObserved(connection, context);
		});
	dispatcher_.Register<SurfaceObserved>(
		[this](const ipc::ConnectionInfo& connection, const ipc::RawEventHeader&, const SurfaceObserved& surface) {
			HandleSurfaceObserved(connection, surface);
		});
	dispatcher_.Register<SurfaceDestroyed>(
		[this](const ipc::ConnectionInfo& connection, const ipc::RawEventHeader&, const SurfaceDestroyed& surface) {
			HandleSurfaceDestroyed(connection, surface);
		});
	dispatcher_.Register<PresentObserved>(
		[this](const ipc::ConnectionInfo& connection, const ipc::RawEventHeader&, const PresentObserved& present) {
			HandlePresentObserved(connection, present);
		});
	// Record types registered by other Frame-channel modules (for example work counts) are accepted from the first
	// packet, and dropped until their recorder consumer binds, so an early record never closes the connection.
	ipc::DeclareRecords(ipc::ChannelKind::Frame, dispatcher_);
	stats_.testStallMs = testStallMs_;
	if (testStallMs_ > 0) {
		diag::LogEvent(Level::Warn, diag::kIpcTestStall, diag::LogFields{}.Add("stall_ms", testStallMs_),
					   "{} is set: Frame ingest sleeps after every record (test only)", ipc::kTestIpcStallMsEnv);
	}
}

int FrameChannelHandler::TestStallMsFromEnv()
{
	const char* raw = std::getenv(ipc::kTestIpcStallMsEnv);
	if (raw == nullptr) {
		return 0;
	}
	try {
		return std::max(0, std::stoi(raw));
	} catch (const std::exception&) {
		return 0;
	}
}

FrameChannelStats FrameChannelHandler::Stats() const
{
	FrameChannelStats stats;
	{
		const std::lock_guard lock(statsMutex_);
		stats = stats_;
	}
	stats.arbiter = arbiter_.Stats();
	stats.undeliveredRecords = dispatcher_.UndeliveredRecords();
	stats.undeliveredByType = dispatcher_.UndeliveredByType();
	return stats;
}

void FrameChannelHandler::OnConnected(const ipc::ConnectionInfo& connection)
{
	const std::lock_guard lock(statsMutex_);
	++stats_.connections;
	++stats_.openConnections;
	(void)PidEntry_(connection.pid);
}

bool FrameChannelHandler::OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
								   ipc::PacketReader& reader)
{
	const bool known = dispatcher_.Dispatch(connection, header, reader);
	if (known && testStallMs_ > 0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(testStallMs_));
	}
	return known;
}

void FrameChannelHandler::OnDropped(const ipc::ConnectionInfo& connection, const ipc::DroppedReport& report)
{
	uint64_t total = 0;
	uint64_t reportIndex = 0;
	{
		const std::lock_guard lock(statsMutex_);
		stats_.layerReportedDrops += report.count;
		total = stats_.layerReportedDrops;
		reportIndex = stats_.dropReports++;
	}
	if (reportIndex < kDropReportLogsAlways || reportIndex % 64 == 0) {
		diag::LogEvent(Level::Warn, diag::kIpcLayerDropped,
					   diag::LogFields{}
						   .Add("pid", connection.pid)
						   .Add("message_type", report.messageType)
						   .Add("count", report.count)
						   .Add("total", total),
					   "graphics runtime dropped Frame events because the recorder fell behind");
	}
}

void FrameChannelHandler::OnDisconnected(const ipc::ConnectionInfo&)
{
	const std::lock_guard lock(statsMutex_);
	--stats_.openConnections;
}

void FrameChannelHandler::HandleContextObserved(const ipc::ConnectionInfo& connection, const ContextObserved& context)
{
	{
		const std::lock_guard lock(statsMutex_);
		++stats_.contextsObserved;
		if (FramePidStats* entry = PidEntry_(connection.pid)) {
			++entry->contexts;
		}
	}
	diag::LogEvent(Level::Debug, diag::kCtxObserved,
				   diag::LogFields{}
					   .Add("pid", connection.pid)
					   .Add("context_id", context.contextId)
					   .Add("device_name", context.deviceName.Str()),
				   "graphics context observed");
	(void)arbiter_.OnContextObserved((int)connection.pid);
}

void FrameChannelHandler::HandleSurfaceObserved(const ipc::ConnectionInfo& connection, const SurfaceObserved& surface)
{
	{
		const std::lock_guard lock(statsMutex_);
		++stats_.surfacesObserved;
		if (FramePidStats* entry = PidEntry_(connection.pid)) {
			++entry->surfaces;
		}
	}
	diag::LogEvent(Level::Debug, diag::kSurfaceObserved,
				   diag::LogFields{}
					   .Add("pid", connection.pid)
					   .Add("surface_id", surface.surfaceId)
					   .Add("context_id", surface.contextId)
					   .Add("width", surface.width)
					   .Add("height", surface.height)
					   .Add("format", surface.format)
					   .Add("images", surface.imageCount),
				   "presentable surface observed");
}

void FrameChannelHandler::HandleSurfaceDestroyed(const ipc::ConnectionInfo& connection, const SurfaceDestroyed& surface)
{
	{
		const std::lock_guard lock(statsMutex_);
		++stats_.surfacesDestroyed;
	}
	diag::LogEvent(Level::Debug, diag::kSurfaceDestroyed,
				   diag::LogFields{}.Add("pid", connection.pid).Add("surface_id", surface.surfaceId),
				   "presentable surface destroyed");
}

void FrameChannelHandler::HandlePresentObserved(const ipc::ConnectionInfo& connection, const PresentObserved& present)
{
	const auto pid = (int)connection.pid;
	(void)arbiter_.OnPresent(pid, present.swapchainHandle, present.status);
	const bool accepted = arbiter_.Accepts(pid);
	// A failed present (e.g. OUT_OF_DATE during a resize) displayed nothing, so it is not a frame.
	const bool failed = !PresentSucceeded(present.status);
	bool ingested = false;
	if (accepted && !failed) {
		// Called under the lock so SetPresentHandler waits for an in-flight call (the handler's owner may be
		// tearing down).
		const std::lock_guard lock(handlerMutex_);
		if (presentHandler_) {
			presentHandler_(PresentSample{
				.pid = connection.pid,
				.surfaceId = present.surfaceId,
				.serial = present.serial,
				.swapchainHandle = present.swapchainHandle,
				.startNs = present.startNs,
				.endNs = present.endNs,
			});
			ingested = true;
		}
	}
	bool firstWithoutHandler = false;
	{
		const std::lock_guard lock(statsMutex_);
		++stats_.presentsReceived;
		FramePidStats* entry = PidEntry_(connection.pid);
		if (entry != nullptr) {
			++entry->presentsReceived;
		}
		if (!accepted) {
			++stats_.presentsFiltered;
		} else if (failed) {
			++stats_.presentsFailed;
		} else if (!ingested) {
			firstWithoutHandler = stats_.presentsWithoutHandler++ == 0;
		} else {
			++stats_.presentsIngested;
			if (entry != nullptr) {
				++entry->presentsIngested;
			}
		}
	}
	if (!ingested) {
		if (failed && accepted) {
			spdlog::debug("Frame channel: skipped failed present pid={} swapchain=0x{:x} result={}", pid,
						  present.swapchainHandle, present.apiResult);
		}
		if (firstWithoutHandler) {
			spdlog::info("Frame channel: presents from pid={} arrive before measurement is bound; they are counted "
						 "as presents_without_handler (a few at lock-on are normal)",
						 pid);
		}
		return;
	}
	if (!loggedFirstIngest_.exchange(true)) {
		spdlog::info("Frame channel: first present ingested pid={} swapchain=0x{:x} result={}", pid,
					 present.swapchainHandle, present.apiResult);
	}
}

std::optional<int> FrameChannelHandler::LockedPresenterPid() const { return arbiter_.LockedPid(); }

void FrameChannelHandler::SetLockedPidHandler(std::function<void(int)> handler)
{
	arbiter_.SetLockedPidHandler(std::move(handler));
}

void FrameChannelHandler::SetPresentHandler(std::function<void(const PresentSample&)> handler)
{
	const std::lock_guard lock(handlerMutex_);
	presentHandler_ = std::move(handler);
}

FramePidStats* FrameChannelHandler::PidEntry_(const uint32_t pid)
{
	for (FramePidStats& entry : stats_.pids) {
		if (entry.pid == pid) {
			return &entry;
		}
	}
	if (stats_.pids.size() >= kMaxTrackedPids) {
		return nullptr;
	}
	return &stats_.pids.emplace_back(FramePidStats{.pid = pid});
}
} // namespace pmon::lin::msr::present
