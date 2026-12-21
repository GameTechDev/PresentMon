// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayChannelClient.h>
#include <SeriesStore.h>

#include <Ui/Components.h>
#include <Ui/Semantic.h>
#include <Ui/UiStore.h>
#include <Ui/backend/ImGuiBackend.h>

#include <InjectedFramework/Identity.h>
#include <InjectedFramework/Inspection.h>
#include <InjectedFramework/ModuleServices.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct ImDrawData;

namespace pmon::lin::ovl {
/// Surface and present one overlay UI frame is rendered for.
struct OverlayFrameTarget
{
	/// Presented surface.
	ifr::SurfaceId surface = 0;
	/// Present serial of that surface.
	uint64_t presentSerial = 0;
	/// Output width in pixels.
	uint32_t width = 0;
	/// Output height in pixels.
	uint32_t height = 0;
	/// Monotonic frame time.
	int64_t nowNs = 0;
};

/// Bounded data the overlay rendered (inspection).
struct OverlayMetricsView
{
	/// Per-series buffer state in series id order.
	std::vector<SeriesStatsEntry> series{};
	/// Series store counters (records applied, unknown ids).
	SeriesStoreCounters seriesCounters{};
	/// Recorder Control records applied to the store so far.
	uint64_t appliedControlRecords = 0;
	/// Store generation of the newest frame shown with a present (0 before the first); a frame the store hides
	/// the overlay for counts.
	uint64_t renderedGeneration = 0;
	/// Present serial of that frame (0 before the first).
	uint64_t renderedPresentSerial = 0;
};

/// `view` as the `pmon.overlay_metrics` JSON document (inspection `metrics` section).
[[nodiscard]] std::string FormatOverlayMetricsJson(const OverlayMetricsView& view);

/** API-neutral half of the overlay module: the UI store replica, Overlay channel consumption, the retained panel,
 * and the series store. An API adapter drives one UI frame per drawn present in the deterministic order:
 *
 * 1. BeginFrame: consume the newest control inbox state and apply recorder visibility changes, committing one
 *    generation per change. Returns whether this process draws at all.
 * 2. RenderFrame: take one snapshot, render the component tree through the ImGui backend, record semantic nodes,
 *    and publish the completed semantic tree.
 * 3. FrameDone: the API feature reports whether the frame's draw data reached the present. Only then is the
 *    frame reported: an inspection armed at this present gets the UI tree (whenever a tree or surface section was
 * requested, so pixels join a generation; unavailable when not drawn) and the metrics view. A frame with nothing to
 * draw is finished by RenderFrame itself (drawn when the store hides the overlay).
 *
 * Presents the feature does not render at all (not isPresenter, ineligible swapchain) still answer an armed
 * inspection through AnswerUndrawn.
 *
 * Thread-safe: every member serializes on one mutex. Frame calls come from the API feature (one present at a time);
 * Inspection getters may be called from anywhere. Recorder records are sent after the mutex is released. */
class OverlaySession final
{
public:
	/// Session on the module's Overlay control channel (registers its handlers and connects) answering the module's
	/// inspection port.
	explicit OverlaySession(ifr::ModuleServices& services);
	~OverlaySession();
	OverlaySession(const OverlaySession&) = delete;
	OverlaySession& operator=(const OverlaySession&) = delete;

	/// Frame step 1 (see class doc); true when this process draws (recorder-locked presenter, or no recorder configured).
	bool BeginFrame();
	/// Frame step 2 for `target`; draw data when something is visible (FrameDone must follow), else null. The
	/// draw data stays valid until the next RenderFrame.
	[[nodiscard]] const ImDrawData* RenderFrame(const OverlayFrameTarget& target);
	/// Frame step 3: whether the draw data RenderFrame returned for `presentSerial` was submitted with the present.
	void FrameDone(uint64_t presentSerial, bool drawn);
	/// Answers an inspection armed at `surface` / `presentSerial`, which the feature does not render: the UI tree is
	/// unavailable for `reason`; the metrics view is sent as is.
	void AnswerUndrawn(ifr::SurfaceId surface, uint64_t presentSerial, const std::string& reason);
	/// Font atlas the renderer uploads; valid once RenderFrame returned draw data.
	[[nodiscard]] const ui::FontAtlas& Fonts() const;

	/// Committed store state.
	[[nodiscard]] ui::UiStateSnapshot Snapshot() const;
	/// Newest published semantic tree (empty before the first rendered frame).
	[[nodiscard]] ui::SemanticTree LatestTree() const;
	/// Metric buffers and rendered-frame identity.
	[[nodiscard]] OverlayMetricsView Metrics() const;

	/// Series replica (tests and inspection; handlers write it from the I/O thread).
	[[nodiscard]] SeriesStore& Series() { return series_; }
private:
	/// Frame RenderFrame returned draw data for; FrameDone finishes it.
	struct PendingFrame_
	{
		/// Surface, present serial, and store generation of the frame.
		ifr::SurfaceId surface = 0;
		uint64_t presentSerial = 0;
		uint64_t generation = 0;
		/// Inspection armed at this present, if any.
		std::optional<ifr::ArmedInspection> armed = std::nullopt;
		/// UI tree JSON for `armed`.
		std::optional<std::string> treeJson = std::nullopt;
	};
	/// Records of one finished frame, sent after `mutex_` is released.
	struct FrameAnswers_
	{
		/// Inspection the parts answer (nothing is sent for it when empty).
		std::optional<ifr::ArmedInspection> armed = std::nullopt;
		/// Store generation the parts reflect.
		uint64_t generation = 0;
		/// UI tree part: status and JSON or reason.
		std::optional<std::pair<ipc::InspectStatus, std::string>> tree = std::nullopt;
		/// Metrics part JSON.
		std::optional<std::string> metricsJson = std::nullopt;
	};

	/// Records `frame` as drawn or not (for `notDrawnReason`) and returns what to send. Caller holds `mutex_`.
	[[nodiscard]] FrameAnswers_ FinishFrame_(PendingFrame_ frame, bool drawn, const std::string& notDrawnReason);
	/// Sends `answers`; caller does not hold `mutex_`.
	void SendAnswers_(FrameAnswers_& answers);
	/// Logs channel status and targeting transitions and the first series points; caller holds `mutex_`.
	void ReportChannelState_(const OverlayChannelState& state);
	/// Metrics view naming `generation` / `presentSerial` as the rendered frame; caller holds `mutex_`.
	[[nodiscard]] OverlayMetricsView MetricsView_(uint64_t generation, uint64_t presentSerial) const;

	/// Serializes every member.
	mutable std::mutex mutex_;
	/// Replica of the recorder's series (written by channel handlers, read at render).
	SeriesStore series_;
	/// Overlay channel endpoint.
	OverlayChannelClient channel_;
	/// Module inspection port.
	ifr::InspectionPort& inspection_;
	/// Retained component tree (immutable after construction).
	ui::ComponentPtr root_;
	/// UI state replica.
	ui::UiStore store_;
	/// ImGui backend; created on the first rendered frame (processes that never draw pay nothing).
	std::unique_ptr<ui::ImGuiBackend> backend_;
	/// Newest published semantic tree.
	ui::SemanticTree tree_;
	/// Monotonic time of the previous rendered frame; 0 before the first.
	int64_t lastFrameNs_ = 0;
	/// Recorder Control records already applied to the store.
	uint64_t appliedControlCount_ = 0;
	/// Frame waiting for FrameDone.
	std::optional<PendingFrame_> pendingFrame_;
	/// See OverlayMetricsView.
	uint64_t renderedGeneration_ = 0;
	/// See OverlayMetricsView.
	uint64_t renderedPresentSerial_ = 0;
	/// Last channel status reported to the log.
	OverlayChannelStatus reportedStatus_ = OverlayChannelStatus::Disabled;
	/// Targeting state last reported to the log.
	bool reportedPresenter_ = false;
	/// Set once the first series points were logged.
	bool loggedSeries_ = false;
};
} // namespace pmon::lin::ovl
