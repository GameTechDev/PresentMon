// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <OverlaySession.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/Framework.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

namespace ovl = pmon::lin::ovl;
namespace ifr = pmon::lin::ifr;
namespace ipc = pmon::lin::ipc;
namespace ui = pmon::lin::ui;
using Catch::Approx;

namespace {
constexpr int64_t kMs = 1'000'000;

/// Node with `id` in `tree`, or null.
const ui::SemanticNode* Find_(const ui::SemanticTree& tree, const std::string& id)
{
	const auto it = std::ranges::find(tree.nodes, id, &ui::SemanticNode::id);
	return it != tree.nodes.end() ? &*it : nullptr;
}

/// Runs one full session frame for surface `surface`; returns whether draw data came back.
bool Frame_(ovl::OverlaySession& session, const ifr::SurfaceId surface, const uint64_t serial, const int64_t nowNs)
{
	if (!session.BeginFrame()) {
		return false;
	}
	const bool drawn = session.RenderFrame(ovl::OverlayFrameTarget{
						   .surface = surface,
						   .presentSerial = serial,
						   .width = 1280,
						   .height = 720,
						   .nowNs = nowNs,
					   }) != nullptr;
	if (drawn) {
		session.FrameDone(serial, true);
	}
	return drawn;
}
} // namespace

namespace {
/// Wire point with a double value.
pmon::lin::ovl::SeriesPoint Point_(const uint16_t seriesId, const int64_t timestampNs, const double value)
{
	return pmon::lin::ovl::SeriesPoint{.seriesId = seriesId,
									   .timestampNs = timestampNs,
									   .tag = (uint8_t)pmon::lin::ovl::SeriesTag::Double,
									   .payload = std::bit_cast<std::uint64_t>(value)};
}

/// Schema entry for series `id`.
pmon::lin::ovl::SeriesDescriptor Descriptor_(const uint16_t id, const char* token,
											 const pmon::lin::ovl::SeriesRole role)
{
	return pmon::lin::ovl::SeriesDescriptor{
		.seriesId = id,
		.token = pmon::lin::ipc::BoundedString<pmon::lin::ovl::kSeriesTokenBytes>(std::string(token)),
		.kind = (uint8_t)pmon::lin::ovl::SeriesTag::Double,
		.role = (uint8_t)role,
		.periodNs = role == pmon::lin::ovl::SeriesRole::Readout ? 100'000'000ull : 0,
	};
}
} // namespace

TEST_CASE("Series store applies schema, points, and clears and counts unknown ids", "[unit][ci][overlay]")
{
	ovl::SeriesStore store;
	ovl::SeriesPoints early;
	early.points.Push(Point_(1, 10, 1.0));
	store.ApplyPoints(early);
	CHECK(store.Counters().unknownPoints == 1);

	ovl::SeriesSchema schema;
	schema.series.Push(Descriptor_(1, "fps", ovl::SeriesRole::Readout));
	schema.series.Push(Descriptor_(2, "frame_time_raw", ovl::SeriesRole::Graph));
	store.ApplySchema(schema);
	ovl::SeriesPoints points;
	points.points.Push(Point_(1, 10, 60.0));
	points.points.Push(Point_(2, 10, 16.0));
	points.points.Push(Point_(2, 20, 17.0));
	points.points.Push(ovl::SeriesPoint{.seriesId = 2, .timestampNs = 30});
	points.points.Push(Point_(9, 1, 0.0));
	store.ApplyPoints(points);
	CHECK(store.Counters().pointsApplied == 4);
	CHECK(store.Counters().unknownPoints == 2);

	ui::SeriesFrame frame = store.Frame();
	REQUIRE(frame.Find("fps"));
	CHECK(frame.Find("fps")->Newest() == 60.0);
	REQUIRE(frame.Find("frame_time_raw"));
	CHECK(frame.Find("frame_time_raw")->points.size() == 3);
	CHECK(frame.Find("frame_time_raw")->points.back().missing);
	CHECK(frame.Find("frame_time_raw")->stats.missing == 1);

	// An unchanged schema keeps points; a clear empties one or all series.
	store.ApplySchema(schema);
	CHECK(store.Frame().Find("fps")->points.size() == 1);
	store.ApplyClear(ovl::SeriesClear{.seriesId = 2});
	CHECK(store.Frame().Find("frame_time_raw")->points.empty());
	CHECK(store.Frame().Find("fps")->points.size() == 1);
	store.ApplyClear(ovl::SeriesClear{});
	CHECK(store.Frame().Find("fps")->points.empty());

	// The window applies to graphs.
	for (int i = 0; i < 100; ++i) {
		ovl::SeriesPoints one;
		one.points.Push(Point_(2, i * 100 * kMs, 1.0));
		store.ApplyPoints(one);
	}
	store.SetWindowMs(2000);
	const ui::SeriesSnapshot raw = *store.Frame().Find("frame_time_raw");
	CHECK(raw.windowMs == 2000);
	CHECK(raw.points.size() == 21);
	CHECK(raw.stats.capacity == 2000);

	// A new schema drops series that are gone.
	ovl::SeriesSchema smaller;
	smaller.series.Push(Descriptor_(1, "fps", ovl::SeriesRole::Readout));
	store.ApplySchema(smaller);
	CHECK(store.Frame().Find("frame_time_raw") == nullptr);
	store.Reset();
	CHECK(store.Frame().All().empty());
}

TEST_CASE("Overlay session renders the panel and publishes its semantic tree", "[unit][ci][overlay]")
{
	ifr::Framework runtime(ifr::FrameworkConfig{.api = ipc::GraphicsApi::Vulkan});
	ovl::OverlaySession session(runtime.Services());
	CHECK(session.LatestTree().nodes.empty());

	// Standalone (no recorder): the session draws. ImGui measures the new window on the first frame.
	CHECK_FALSE(Frame_(session, 7, 1, 1 * kMs));
	CHECK(Frame_(session, 7, 2, 2 * kMs));
	const ui::SemanticTree tree = session.LatestTree();
	CHECK(tree.surfaceId == 7);
	CHECK(tree.presentSerial == 2);
	CHECK(tree.generation == 0);
	REQUIRE(Find_(tree, "overlay.root"));
	REQUIRE(Find_(tree, "overlay.main"));
	for (const char* id : {"overlay.title", "overlay.frame_time", "overlay.fps", "overlay.gpu_util", "overlay.gpu_temp",
						   "overlay.cpu_util", "overlay.cpu_temp", "overlay.frame_time_plot"}) {
		const ui::SemanticNode* node = Find_(tree, id);
		REQUIRE(node);
		CHECK(node->parent == "overlay.main");
		CHECK((node->flags & ui::kNodeVisible) != 0);
	}
	CHECK(Find_(tree, "overlay.gpu_util")->value == "NA");
	CHECK(session.Fonts().Width() > 0);
	CHECK(session.Metrics().renderedPresentSerial == 2);

	// Recorder series show in the panel; the readouts bind by token.
	ovl::SeriesSchema schema;
	schema.series.Push(Descriptor_(0, "frame_time", ovl::SeriesRole::Readout));
	schema.series.Push(Descriptor_(1, "fps", ovl::SeriesRole::Readout));
	schema.series.Push(Descriptor_(6, "frame_time_raw", ovl::SeriesRole::Graph));
	session.Series().ApplySchema(schema);
	ovl::SeriesPoints points;
	points.points.Push(Point_(0, 550 * kMs, 10.0));
	points.points.Push(Point_(1, 550 * kMs, 100.0));
	session.Series().ApplyPoints(points);
	for (int i = 0; i < 20; ++i) {
		ovl::SeriesPoints raw;
		raw.points.Push(Point_(6, 300 * kMs + i * 10 * kMs, 10.0));
		session.Series().ApplyPoints(raw);
	}
	const ovl::OverlayMetricsView metrics = session.Metrics();
	REQUIRE(metrics.series.size() == 3);
	CHECK(metrics.series[0].token == "frame_time");
	CHECK(metrics.series[0].stats.size == 1);
	CHECK(metrics.series[0].stats.newest == Approx(10.0));
	CHECK(metrics.series[1].stats.newest == Approx(100.0));
	CHECK(metrics.series[2].stats.size == 20);
	CHECK(metrics.seriesCounters.unknownPoints == 0);
	CHECK(Frame_(session, 7, 60, 600 * kMs));
	CHECK(Find_(session.LatestTree(), "overlay.frame_time")->value == "10.00");
	CHECK(Find_(session.LatestTree(), "overlay.fps")->value == "100.0");
	CHECK(Find_(session.LatestTree(), "overlay.frame_time_plot")->value == "samples=20 min=10.00 max=10.00");
}

TEST_CASE("Overlay session reports only frames that reached the present", "[unit][ci][overlay]")
{
	ifr::Framework runtime(ifr::FrameworkConfig{.api = ipc::GraphicsApi::Vulkan});
	ovl::OverlaySession session(runtime.Services());
	(void)Frame_(session, 1, 1, 1 * kMs);
	REQUIRE(Frame_(session, 1, 2, 2 * kMs));
	CHECK(session.Metrics().renderedPresentSerial == 2);

	REQUIRE(session.BeginFrame());
	REQUIRE(session.RenderFrame(ovl::OverlayFrameTarget{
				.surface = 1, .presentSerial = 3, .width = 1280, .height = 720, .nowNs = 3 * kMs}) != nullptr);
	session.FrameDone(3, false);
	CHECK(session.Metrics().renderedPresentSerial == 2);
	// No frame is pending for another serial.
	session.FrameDone(4, true);
	CHECK(session.Metrics().renderedPresentSerial == 2);

	REQUIRE(Frame_(session, 1, 4, 4 * kMs));
	CHECK(session.Metrics().renderedPresentSerial == 4);
}
