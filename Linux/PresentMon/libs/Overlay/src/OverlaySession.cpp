// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <OverlaySession.h>

#include <InjectedFramework/Log.h>

#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <format>
#include <iterator>
#include <utility>
#include <vector>

namespace pmon::lin::ovl {
using namespace util;

namespace {
/// Short label for channel status logs.
const char* StatusName_(const OverlayChannelStatus status)
{
	switch (status) {
	case OverlayChannelStatus::Disabled:
		return "disabled";
	case OverlayChannelStatus::Pending:
		return "pending";
	case OverlayChannelStatus::Connected:
		return "connected";
	case OverlayChannelStatus::Failed:
		return "failed";
	case OverlayChannelStatus::Closed:
		return "closed";
	}
	return "unknown";
}

/// The PresentMon panel: hidden as a whole while the store says so; one readout per metric plus a frame-time plot.
ui::ComponentPtr BuildPanel_()
{
	using ui::MetricId;
	std::vector<ui::ComponentPtr> rows;
	rows.push_back(std::make_unique<ui::Text>("overlay.title", "PresentMon", ui::StyleToken::Header));
	rows.push_back(std::make_unique<ui::MetricReadout>("overlay.frame_time", MetricId::FrameTime, "frame_time"));
	rows.push_back(std::make_unique<ui::MetricReadout>("overlay.fps", MetricId::Fps, "fps"));
	rows.push_back(std::make_unique<ui::MetricReadout>("overlay.gpu_util", MetricId::GpuUtil, "gpu_util"));
	rows.push_back(std::make_unique<ui::MetricReadout>("overlay.gpu_temp", MetricId::GpuTemp, "gpu_temp"));
	rows.push_back(std::make_unique<ui::MetricReadout>("overlay.cpu_util", MetricId::CpuUtil, "cpu_util"));
	rows.push_back(std::make_unique<ui::MetricReadout>("overlay.cpu_temp", MetricId::CpuTemp, "cpu_temp"));
	rows.push_back(std::make_unique<ui::Plot>(
		"overlay.frame_time_plot", MetricId::FrameTime,
		std::vector<ui::PlotBinding>{{.seriesToken = "frame_time_raw", .color = ui::StyleToken::PlotLine},
									 {.seriesToken = "frame_time_avg", .color = ui::StyleToken::PlotAverageLine}}));
	return std::make_unique<ui::Conditional>(
		"overlay.root", "Overlay visible", [](const ui::UiState& state) { return state.overlayVisible; },
		std::make_unique<ui::Panel>("overlay.main", "PresentMon", std::move(rows)));
}

/// JSON number for `value`, or null.
std::string JsonNumber_(const std::optional<double>& value) { return value ? std::format("{}", *value) : "null"; }
} // namespace

std::string FormatOverlayMetricsJson(const OverlayMetricsView& view)
{
	std::string json = std::format(
		R"({{"schema":"pmon.overlay_metrics","schema_version":2,)"
		R"("applied_control_records":{},"rendered_generation":{},"rendered_present_serial":{},)"
		R"("series_counters":{{"schemas":{},"point_records":{},"points_applied":{},"unknown_points":{},"clears":{}}},)"
		R"("series":[)",
		view.appliedControlRecords, view.renderedGeneration, view.renderedPresentSerial, view.seriesCounters.schemas,
		view.seriesCounters.pointRecords, view.seriesCounters.pointsApplied, view.seriesCounters.unknownPoints,
		view.seriesCounters.clears);
	bool first = true;
	for (const SeriesStatsEntry& entry : view.series) {
		const ui::SeriesBufferStats& stats = entry.stats;
		std::string token;
		util::diag::AppendJsonEscaped(token, entry.token);
		std::format_to(std::back_inserter(json),
					   R"({}{{"series_id":{},"token":"{}","role":"{}","capacity":{},"size":{},"generation":{},)"
					   R"("dropped":{},"missing":{},"first_ns":{},"last_ns":{},"newest":{},"min":{},"max":{}}})",
					   first ? "" : ",", entry.seriesId, token, entry.use == ui::SeriesUse::Graph ? "graph" : "readout",
					   stats.capacity, stats.size, stats.generation, stats.dropped, stats.missing, stats.firstNs,
					   stats.lastNs, JsonNumber_(stats.newest), JsonNumber_(stats.min), JsonNumber_(stats.max));
		first = false;
	}
	json += "]}";
	return json;
}

OverlaySession::OverlaySession(ifr::ModuleServices& services)
	: channel_(services.Control(ipc::ChannelKind::Overlay), series_)
	, inspection_(services.Inspection())
	, root_(BuildPanel_())
{
	// Connect at install so the I/O thread exists before the first present.
	channel_.Connect();
}

OverlaySession::~OverlaySession() = default;

bool OverlaySession::BeginFrame()
{
	std::unique_lock lock(mutex_);
	const OverlayChannelState& channel = channel_.DrainLatest();
	ReportChannelState_(channel);

	// Recorder state arrives as complete control records; each new one sets the panel visibility.
	if (channel.controlCount != appliedControlCount_) {
		appliedControlCount_ = channel.controlCount;
		(void)store_.SetVisible(channel.visible);
	}

	// Only the recorder's locked presenter draws; without a configured channel there is no lock to wait for.
	const bool draws = channel.isPresenter || channel.status == OverlayChannelStatus::Disabled;
	return draws;
}

const ImDrawData* OverlaySession::RenderFrame(const OverlayFrameTarget& target)
{
	std::unique_lock lock(mutex_);
	if (!backend_) {
		backend_ = std::make_unique<ui::ImGuiBackend>();
	}
	const float deltaSeconds = lastFrameNs_ > 0 ? (float)(target.nowNs - lastFrameNs_) / 1.0e9f : 0.0f;
	lastFrameNs_ = target.nowNs;

	const ui::UiStateSnapshot snapshot = store_.Snapshot();
	const ui::SeriesFrame seriesFrame = series_.Frame();
	ui::FrameOutput output = backend_->RenderFrame(
		*root_, snapshot, seriesFrame,
		ui::FrameRequest{.width = target.width, .height = target.height, .deltaSeconds = deltaSeconds});
	tree_ = ui::SemanticTree{
		.generation = snapshot.generation,
		.surfaceId = target.surface,
		.presentSerial = target.presentSerial,
		.frameNs = target.nowNs,
		.nodes = std::move(output.nodes),
	};

	PendingFrame_ frame{
		.surface = target.surface,
		.presentSerial = target.presentSerial,
		.generation = snapshot.generation,
		.armed = inspection_.ArmedAt(target.surface, target.presentSerial),
	};
	if (frame.armed && (frame.armed->Wants(ipc::InspectSection::UiTree) ||
						(frame.armed->sections & ipc::kInspectSurfaceSections) != 0)) {
		frame.treeJson = ui::FormatSemanticTreeJson(tree_);
	}
	if (output.vertexCount > 0) {
		pendingFrame_ = std::move(frame);
		return output.drawData;
	}
	// Nothing to draw: a hidden overlay is what this present shows; a visible one not laid out yet (ImGui hides a
	// new window for one frame) is not.
	FrameAnswers_ answers = FinishFrame_(std::move(frame), !snapshot.state.overlayVisible,
										 "the overlay panel was not laid out for this present yet");
	lock.unlock();
	SendAnswers_(answers);
	return nullptr;
}

void OverlaySession::FrameDone(const uint64_t presentSerial, const bool drawn)
{
	std::unique_lock lock(mutex_);
	if (!pendingFrame_ || pendingFrame_->presentSerial != presentSerial) {
		return;
	}
	FrameAnswers_ answers = FinishFrame_(*std::exchange(pendingFrame_, std::nullopt), drawn,
										 "the overlay frame for this present was not drawn");
	lock.unlock();
	SendAnswers_(answers);
}

void OverlaySession::AnswerUndrawn(const ifr::SurfaceId surface, const uint64_t presentSerial,
								   const std::string& reason)
{
	const std::optional<ifr::ArmedInspection> armed = inspection_.ArmedAt(surface, presentSerial);
	if (!armed) {
		return;
	}
	FrameAnswers_ answers{.armed = armed, .generation = store_.Generation()};
	{
		const std::lock_guard lock(mutex_);
		if (armed->Wants(ipc::InspectSection::UiTree)) {
			answers.tree.emplace(ipc::InspectStatus::Unavailable, reason);
		}
		if (armed->Wants(ipc::InspectSection::Metrics)) {
			answers.metricsJson = FormatOverlayMetricsJson(MetricsView_(renderedGeneration_, renderedPresentSerial_));
		}
	}
	SendAnswers_(answers);
}

OverlaySession::FrameAnswers_ OverlaySession::FinishFrame_(PendingFrame_ frame, const bool drawn,
														   const std::string& notDrawnReason)
{
	FrameAnswers_ answers{.armed = frame.armed, .generation = frame.generation};
	if (drawn) {
		renderedGeneration_ = frame.generation;
		renderedPresentSerial_ = frame.presentSerial;
	}
	if (frame.treeJson) {
		if (drawn) {
			answers.tree.emplace(ipc::InspectStatus::Ok, std::move(*frame.treeJson));
		} else {
			answers.tree.emplace(ipc::InspectStatus::Unavailable, notDrawnReason);
		}
	}
	if (frame.armed && frame.armed->Wants(ipc::InspectSection::Metrics)) {
		answers.metricsJson = FormatOverlayMetricsJson(MetricsView_(renderedGeneration_, renderedPresentSerial_));
	}
	return answers;
}

void OverlaySession::SendAnswers_(FrameAnswers_& answers)
{
	if (!answers.armed) {
		return;
	}
	if (answers.tree) {
		inspection_.SendPart(*answers.armed, ipc::InspectSection::UiTree, answers.tree->first, answers.generation,
							 std::move(answers.tree->second));
	}
	if (answers.metricsJson) {
		inspection_.SendPart(*answers.armed, ipc::InspectSection::Metrics, ipc::InspectStatus::Ok, answers.generation,
							 std::move(*answers.metricsJson));
	}
}

const ui::FontAtlas& OverlaySession::Fonts() const
{
	const std::lock_guard lock(mutex_);
	return backend_->Fonts();
}

ui::UiStateSnapshot OverlaySession::Snapshot() const
{
	const std::lock_guard lock(mutex_);
	return store_.Snapshot();
}

ui::SemanticTree OverlaySession::LatestTree() const
{
	const std::lock_guard lock(mutex_);
	return tree_;
}

OverlayMetricsView OverlaySession::Metrics() const
{
	const std::lock_guard lock(mutex_);
	return MetricsView_(renderedGeneration_, renderedPresentSerial_);
}

OverlayMetricsView OverlaySession::MetricsView_(const uint64_t generation, const uint64_t presentSerial) const
{
	OverlayMetricsView view{
		.appliedControlRecords = appliedControlCount_,
		.renderedGeneration = generation,
		.renderedPresentSerial = presentSerial,
	};
	view.series = series_.Stats();
	view.seriesCounters = series_.Counters();
	return view;
}

void OverlaySession::ReportChannelState_(const OverlayChannelState& state)
{
	if (state.status != reportedStatus_) {
		reportedStatus_ = state.status;
		switch (state.status) {
		case OverlayChannelStatus::Connected:
			ifr::Log(log::Level::Info, "overlay channel connected");
			break;
		case OverlayChannelStatus::Failed:
			ifr::Log(log::Level::Warn, "overlay channel unavailable ({}); panel stays hidden",
					 ipc::ClientChannelStateToken(state.transport));
			break;
		case OverlayChannelStatus::Closed:
			ifr::Log(log::Level::Info, "overlay channel closed by recorder; panel hidden");
			break;
		case OverlayChannelStatus::Disabled:
		case OverlayChannelStatus::Pending:
			ifr::Log(log::Level::Debug, "overlay channel {}", StatusName_(state.status));
			break;
		}
	}
	if (state.isPresenter != reportedPresenter_) {
		reportedPresenter_ = state.isPresenter;
		if (state.isPresenter) {
			ifr::Log(log::Level::Info, "overlay: selected as the locked presenter; drawing panel");
		} else {
			ifr::Log(log::Level::Info, "overlay: no longer the locked presenter; panel hidden");
		}
	}
	if (!loggedSeries_) {
		if (const SeriesStoreCounters counters = series_.Counters(); counters.pointsApplied > 0) {
			loggedSeries_ = true;
			ifr::Log(log::Level::Info, "overlay channel series points received (first of {} point(s))",
					 counters.pointsApplied);
		}
	}
}
} // namespace pmon::lin::ovl
