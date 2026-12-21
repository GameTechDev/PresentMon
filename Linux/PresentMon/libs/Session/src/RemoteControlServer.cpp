// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "RemoteControlServer.h"

#include "SessionIpcListener.h"

#include <Ipc/PacketCodec.h>
#include <CommonUtilities/MonotonicClock.h>
#include <CommonUtilities/Version.h>
#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/RecorderLogEvent.h>

#include <spdlog/spdlog.h>

#include <unistd.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <utility>

namespace pmon::lin::ses {
using namespace util;
using json = nlohmann::json;

namespace {
/// How long a request waits for the armed present's answers.
constexpr auto kInspectTimeout = std::chrono::milliseconds(5000);

/// Returns the current UTC time in the manifest format.
[[nodiscard]] std::string UtcNow_()
{
	return std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
}

/// Dumps JSON while replacing malformed UTF-8 bytes.
[[nodiscard]] std::string Dump_(const json& value)
{
	return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Converts frame-channel state to the recorder metrics document.
[[nodiscard]] json FrameJson_(const msr::present::FrameChannelStats& frame)
{
	json pids = json::array();
	for (const msr::present::FramePidStats& p : frame.pids) {
		pids.push_back({
			{"pid", p.pid},
			{"presents_received", p.presentsReceived},
			{"presents_ingested", p.presentsIngested},
			{"contexts", p.contexts},
			{"surfaces", p.surfaces},
		});
	}
	return json{
		{"connections", frame.connections},
		{"open_connections", frame.openConnections},
		{"contexts_observed", frame.contextsObserved},
		{"surfaces_observed", frame.surfacesObserved},
		{"surfaces_destroyed", frame.surfacesDestroyed},
		{"presents_received", frame.presentsReceived},
		{"presents_ingested", frame.presentsIngested},
		{"presents_filtered", frame.presentsFiltered},
		{"presents_without_handler", frame.presentsWithoutHandler},
		{"presents_failed", frame.presentsFailed},
		{"layer_reported_drops", frame.layerReportedDrops},
		{"drop_reports", frame.dropReports},
		{"test_stall_ms", frame.testStallMs},
		{"presenter",
		 {
			 {"lock_mode", msr::present::PresenterLockModeToken(frame.arbiter.lockMode)},
			 {"locks", frame.arbiter.locks},
			 {"context_activations", frame.arbiter.contextActivations},
			 {"denylisted_presents", frame.arbiter.denylistedPresents},
		 }},
		{"pids", std::move(pids)},
	};
}

/// Returns the wire token for a captured pixel layout.
[[nodiscard]] const char* LayoutToken_(const ipc::PixelLayout layout)
{
	switch (layout) {
	case ipc::PixelLayout::Bgra8:
		return "bgra8";
	case ipc::PixelLayout::Rgba8:
		return "rgba8";
	case ipc::PixelLayout::Rgb10A2:
		return "rgb10a2";
	case ipc::PixelLayout::Bgr10A2:
		return "bgr10a2";
	}
	return "unknown";
}
} // namespace

RemoteControlServer::RemoteControlServer(SessionIpcListener& listener, insp::InspectionChannelHandler& inspection,
										 RemotePolicy policy)
	: listener_(listener)
	, inspection_(inspection)
	, policy_(policy)
	, reactor_([] {
		ipc::RecorderReactorOptions options{};
		options.name = "remote";
		options.socketPrefix = ipc::kRemoteControlSocketPrefix;
		return options;
	}())
{
	reactor_.AddHandler(*this);
}

RemoteControlServer::~RemoteControlServer()
{
	reactor_.Stop();
	if (!started_) {
		return;
	}
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	requestWake_.notify_all();
	if (requestWorker_.joinable()) {
		requestWorker_.join();
	}
}

void RemoteControlServer::Start()
{
	reactor_.Start();
	started_ = true;
	requestWorker_ = std::thread([this] { RequestLoop_(); });
	diag::LogEvent(log::Level::Info, diag::kRemoteControlListening,
				   diag::LogFields{}.Add("spec", reactor_.SocketSpec()), "remote: listening on {}",
				   reactor_.SocketSpec());
}

std::string RemoteControlServer::SocketSpec() const { return reactor_.SocketSpec(); }

void RemoteControlServer::OnConnected(const ipc::ConnectionInfo&) {}

bool RemoteControlServer::OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
								   ipc::PacketReader& reader)
{
	if (header.messageType != ipc::kRemoteControlRequest) {
		return false;
	}
	HandleRequest_(connection, reader.Read<ipc::RemoteControlRequest>());
	return true;
}

void RemoteControlServer::OnDisconnected(const ipc::ConnectionInfo&) {}

void RemoteControlServer::HandleRequest_(const ipc::ConnectionInfo& connection,
										 const ipc::RemoteControlRequest& request)
{
	const std::string client = request.client.Str();
	diag::LogEvent(log::Level::Info, diag::kRemoteControlRequest,
				   diag::LogFields{}
					   .Add("connection_id", connection.connectionId)
					   .Add("pid", connection.pid)
					   .Add("client", client)
					   .Add("request_id", request.requestId)
					   .Add("sections", request.sections),
				   "remote: request {} from pid={} ({}): sections 0x{:x}", request.requestId, connection.pid, client,
				   request.sections);

	bool queued = false;
	{
		const std::lock_guard lock(mutex_);
		if (requests_.size() < kMaxQueuedRequests) {
			requests_.push_back(QueuedRequest_{.connectionId = connection.connectionId, .request = request});
			queued = true;
		}
	}
	if (!queued) {
		diag::LogEvent(log::Level::Warn, diag::kRemoteControlRequestRejected,
					   diag::LogFields{}
						   .Add("connection_id", connection.connectionId)
						   .Add("pid", connection.pid)
						   .Add("client", client)
						   .Add("request_id", request.requestId)
						   .Add("queued", kMaxQueuedRequests),
					   "remote: rejecting request {} from pid={}: request queue is full", request.requestId,
					   connection.pid);
		SendDocument_(
			connection.connectionId, request.requestId,
			json{{"error", std::format("{} requests are already waiting; retry later", kMaxQueuedRequests)}}.dump());
		return;
	}
	requestWake_.notify_one();
}

void RemoteControlServer::RequestLoop_()
{
	while (true) {
		QueuedRequest_ next;
		{
			std::unique_lock lock(mutex_);
			requestWake_.wait(lock, [&] { return stopping_ || !requests_.empty(); });
			if (stopping_) {
				return;
			}
			next = std::move(requests_.front());
			requests_.pop_front();
		}
		std::string text;
		try {
			text = ServeRequest_(next.request);
		} catch (const std::exception& e) {
			text = json{{"error", e.what()}}.dump();
		}
		SendDocument_(next.connectionId, next.request.requestId, text);
	}
}

void RemoteControlServer::SendDocument_(const uint64_t connectionId, const uint64_t requestId, const std::string& text)
{
	const std::size_t chunks =
		std::max<std::size_t>(1, (text.size() + ipc::kLongTextMaxBytes - 1) / ipc::kLongTextMaxBytes);
	for (std::size_t i = 0; i < chunks; ++i) {
		ipc::RemoteControlResponseChunk chunk{
			.requestId = requestId,
			.index = (uint32_t)i,
			.last = (uint8_t)(i + 1 == chunks ? 1 : 0),
			.text = ipc::LongText{text.substr(i * ipc::kLongTextMaxBytes, ipc::kLongTextMaxBytes)},
		};
		if (!reactor_.PostQueued(connectionId,
								 ipc::MakePacketEncoder(ipc::ChannelKind::RemoteControl,
														ipc::kRemoteControlResponseChunk, std::move(chunk)))) {
			spdlog::warn("remote: answer to request {} on connection {} was cut at chunk {} of {} (send queue full)",
						 requestId, connectionId, i, chunks);
			return;
		}
	}
}

json RemoteControlServer::RecorderMetricsJson_() const
{
	json telemetry = nullptr;
	if (const ovl::OverlayRecorder* handler = listener_.Overlay()) {
		const ovl::OverlayChannelStats stats = handler->Stats();
		json newest = json::array();
		for (const ovl::SeriesNewest& point : stats.newest) {
			json value = nullptr;
			if (point.tag == (uint8_t)ovl::SeriesTag::Double) {
				value = std::bit_cast<double>(point.payload);
			} else if (point.tag == (uint8_t)ovl::SeriesTag::Int64 || point.tag == (uint8_t)ovl::SeriesTag::Enum) {
				value = (int64_t)point.payload;
			} else if (point.tag == (uint8_t)ovl::SeriesTag::UInt64) {
				value = point.payload;
			} else if (point.tag == (uint8_t)ovl::SeriesTag::Bool) {
				value = point.payload != 0;
			}
			newest.push_back(json{{"series_id", point.seriesId}, {"ts_ns", point.timestampNs}, {"value", value}});
		}
		telemetry = {
			{"points_posted", stats.pointsPosted},
			{"post_failures", stats.postFailures},
			{"resyncs", stats.resyncs},
			{"newest", std::move(newest)},
		};
	}
	const std::optional<int> locked = listener_.Frame().LockedPresenterPid();
	return json{
		{"locked_pid", locked ? json(*locked) : json(nullptr)},
		{"frame", FrameJson_(listener_.Frame().Stats())},
		{"overlay_telemetry", std::move(telemetry)},
	};
}

std::string RemoteControlServer::ServeRequest_(const ipc::RemoteControlRequest& request)
{
	// Policy first: a refused request captures nothing and is answered with an error document.
	const RemoteDecision decision = DecideRemoteRequest(policy_, request.command, request.sections, request.bestEffort);
	if (!decision.refusal.empty()) {
		return json{{"error", decision.refusal}}.dump();
	}
	const std::filesystem::path artifactDir = request.artifactDir.value;
	const std::string& artifactPrefix = request.artifactPrefix.value;
	const std::optional<int> lockedPid = listener_.Frame().LockedPresenterPid();
	std::error_code ec;
	const bool artifactDirOk = artifactDir.is_absolute() && std::filesystem::is_directory(artifactDir, ec);
	// The prefix names files inside artifactDir only, so it must not carry a directory part.
	const bool artifactPrefixOk = artifactPrefix.find('/') == std::string::npos;

	// Refused sections are reported with the policy's reason. Granted sections that cannot be captured right now are
	// reported with the reason the capture state gives.
	json unavailable = json::array();
	for (const RemoteRefusal& refusal : decision.refused) {
		unavailable.push_back({{"section", ipc::InspectSectionToken(refusal.section)}, {"reason", refusal.reason}});
	}
	insp::InspectionResult result{};
	const auto rejectGranted = [&](const std::string& reason) {
		for (const ipc::InspectSection section : insp::kInspectSections) {
			if ((decision.granted & (uint32_t)section) != 0) {
				unavailable.push_back({{"section", ipc::InspectSectionToken(section)}, {"reason", reason}});
			}
		}
	};
	// Manifest-only requests (no granted sections) skip the armed present entirely.
	if (decision.granted != 0) {
		// Request arguments are checked before the presenter, so a bad path is reported even with nothing locked.
		if (!artifactDirOk) {
			rejectGranted("the request names no existing absolute artifact directory");
		} else if (!artifactPrefixOk) {
			rejectGranted("the request file prefix contains a path separator");
		} else if (!lockedPid) {
			rejectGranted("no presenter process is locked yet");
		} else {
			result = inspection_.Inspect((uint32_t)*lockedPid, decision.granted, artifactDir, kInspectTimeout,
										 artifactPrefix);
		}
	}

	json document{
		{"manifest",
		 {
			 {"schema", "pmon.dump"},
			 {"schema_version", 1},
			 {"snapshot_id", std::format("{}-{}", getpid(), request.requestId)},
			 {"request_id", request.requestId},
			 {"taken_utc", UtcNow_()},
			 {"taken_mono_ns", MonotonicNowNs()},
			 {"recorder",
			  {{"pid", getpid()}, {"capture_socket", listener_.SocketSpec()}, {"remote_socket", SocketSpec()}}},
			 {"build",
			  {
				  {"version", kPresentMonVersionFull},
				  {"git_sha", kPresentMonGitSha},
				  {"git_dirty", std::string(kPresentMonGitDirty) == "yes"},
				  {"build_type", kPresentMonBuildType},
				  {"identity", ipc::LocalBuildIdentity().label.Str()},
			  }},
		 }},
	};

	json sectionResults = json::array();
	json overlayMetrics = nullptr;
	std::size_t ok = 0;
	for (const insp::SectionResult& entry : result.sections) {
		const char* token = ipc::InspectSectionToken(entry.section);
		if (!entry.ok) {
			unavailable.push_back({{"section", token}, {"reason", entry.reason}});
			continue;
		}
		json body;
		if (entry.file.empty()) {
			body = json::parse(entry.body, nullptr, false);
			if (!body.is_object()) {
				unavailable.push_back({{"section", token}, {"reason", "the graphics runtime sent invalid JSON"}});
				continue;
			}
		}
		++ok;
		json item{{"section", token}, {"generation", entry.generation}};
		if (!entry.file.empty()) {
			item["file"] = entry.file.string();
			item["width"] = entry.width;
			item["height"] = entry.height;
			item["source_layout"] = LayoutToken_(entry.layout);
			item["augmented"] = entry.augmented;
		}
		sectionResults.push_back(std::move(item));
		if (entry.section == ipc::InspectSection::UiTree) {
			document["ui_tree"] = std::move(body);
		} else if (entry.section == ipc::InspectSection::Metrics) {
			overlayMetrics = std::move(body);
		}
	}
	// Metrics exist only when the policy grants the section (they need the overlay); otherwise the request reports why.
	if ((decision.granted & (uint32_t)ipc::InspectSection::Metrics) != 0) {
		document["metrics"] = {{"recorder", RecorderMetricsJson_()}, {"overlay", std::move(overlayMetrics)}};
	}
	document["inspection"] = {
		{"request_id", result.requestId},
		{"pid", lockedPid ? json(*lockedPid) : json(nullptr)},
		{"armed", result.armed},
		{"surface_id", result.surface},
		{"present_serial", result.serial},
		{"armed_ns", result.armedNs},
		{"generation", result.generation ? json(*result.generation) : json(nullptr)},
		{"sections", std::move(sectionResults)},
		{"unavailable", unavailable},
	};
	diag::LogEvent(log::Level::Info, diag::kRemoteControlSnapshot,
				   diag::LogFields{}
					   .Add("request_id", result.requestId)
					   .Add("pid", lockedPid.value_or(0))
					   .Add("armed", result.armed)
					   .Add("surface_id", result.surface)
					   .Add("present_serial", result.serial)
					   .Add("generation", result.generation.value_or(0))
					   .Add("ok", ok)
					   .Add("unavailable", unavailable.size()),
				   "remote: request {} of pid {} armed={} at surface {} serial {}: {} section(s) ok, {} "
				   "unavailable",
				   result.requestId, lockedPid.value_or(0), result.armed, result.surface, result.serial, ok,
				   unavailable.size());
	return Dump_(document);
}
} // namespace pmon::lin::ses
