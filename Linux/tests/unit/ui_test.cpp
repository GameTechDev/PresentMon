// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/Components.h>
#include <Ui/SeriesBuffer.h>
#include <Ui/Metrics.h>
#include <Ui/Semantic.h>
#include <Ui/StyleTokens.h>
#include <Ui/TestAutomation.h>
#include <Ui/UiStore.h>
#include <Ui/backend/ImGuiBackend.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <imgui.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ui = pmon::lin::ui;
using namespace std::string_literals;

namespace {
/// Backend that records primitive calls and reports fixed bounds.
class RecordingBackend_ final : public ui::IUiBackend
{
public:
	void BeginPanel(const std::string& id) override { calls.push_back("begin:" + id); }
	ui::RenderedItem EndPanel() override
	{
		calls.push_back("end");
		return ui::RenderedItem{.bounds = {.x = 1, .y = 2, .width = 100, .height = 50}};
	}
	ui::RenderedItem Text(const std::string& id, const std::string& text, ui::StyleToken) override
	{
		calls.push_back("text:" + id + ":" + text);
		return ui::RenderedItem{.bounds = {.x = 5, .y = 5, .width = 10, .height = 10}, .testItemId = 7};
	}
	ui::RenderedItem Plot(const std::string& id, const std::span<const ui::PlotLine> lines, const float minValue,
						  const float maxValue) override
	{
		std::size_t points = 0;
		std::size_t gaps = 0;
		for (const ui::PlotLine& line : lines) {
			points += line.points.size();
			gaps += (std::size_t)std::ranges::count_if(line.points, [](const auto& p) { return p.missing; });
		}
		calls.push_back("plot:" + id + ":" + std::to_string(points) + ":" + std::to_string(gaps));
		plotLines.assign(lines.begin(), lines.end());
		plotMin = minValue;
		plotMax = maxValue;
		return ui::RenderedItem{};
	}

	/// Primitive calls in order.
	std::vector<std::string> calls;
	/// Lines of the most recent Plot call, in draw order.
	std::vector<ui::PlotLine> plotLines;
	/// Scale range of the most recent Plot call.
	float plotMin = 0.0f;
	/// Scale range of the most recent Plot call.
	float plotMax = 0.0f;
};

/// Renders `root` against `backend` and returns the semantic nodes.
std::vector<ui::SemanticNode> RenderNodes_(const ui::IUiComponent& root, ui::IUiBackend& backend,
										   const ui::UiStateSnapshot& snapshot, const ui::SeriesFrame& series)
{
	ui::SemanticNodeWriter writer;
	ui::UiFrame frame{
		.backend = backend,
		.snapshot = snapshot,
		.series = series,
		.writer = writer,
	};
	root.Render(frame);
	return writer.Take();
}

/// Node with `id`, or null.
const ui::SemanticNode* Find_(const std::vector<ui::SemanticNode>& nodes, const std::string& id)
{
	const auto it = std::ranges::find(nodes, id, &ui::SemanticNode::id);
	return it != nodes.end() ? &*it : nullptr;
}

/// Records every frame it is told about.
class RecordingAdapter_ final : public ui::ITestAutomationAdapter
{
public:
	void OnFrame(const std::span<const ui::SemanticNode> nodes, const uint64_t generation) override
	{
		frames.emplace_back(nodes.begin(), nodes.end());
		generations.push_back(generation);
	}

	/// Nodes per frame.
	std::vector<std::vector<ui::SemanticNode>> frames;
	/// Store generation per frame.
	std::vector<uint64_t> generations;
};
} // namespace

TEST_CASE("UI store commits one generation per visibility change", "[unit][ci][ui]")
{
	ui::UiStore store;
	CHECK(store.Generation() == 0);
	CHECK(store.Snapshot().state.overlayVisible);

	CHECK(store.SetVisible(false));
	CHECK(store.Generation() == 1);
	CHECK_FALSE(store.Snapshot().state.overlayVisible);

	// Setting the current value commits nothing.
	CHECK_FALSE(store.SetVisible(false));
	CHECK(store.Generation() == 1);

	CHECK(store.SetVisible(true));
	const ui::UiStateSnapshot snapshot = store.Snapshot();
	CHECK(snapshot.generation == 2);
	CHECK(snapshot.state.overlayVisible);
}

TEST_CASE("UI metric tokens round-trip and the style resolves every token", "[unit][ci][ui]")
{
	for (std::size_t i = 0; i < ui::kMetricCount; ++i) {
		const ui::MetricInfo& info = ui::DescribeMetric((ui::MetricId)i);
		CHECK(ui::ParseMetric(info.token) == info.id);
	}
	CHECK_FALSE(ui::ParseMetric("nope"));

	const ui::StyleSheet style = ui::ResolveStyle();
	for (const ui::Rgba& color : style.colors) {
		CHECK(color.a > 0.0f);
	}
	CHECK(ui::StyleTokenName(ui::StyleToken::PlotLine) == "plot_line"s);
}

namespace {
/// Spec of a graph series named `token`.
ui::SeriesSpec GraphSpec_(const std::string& token, const uint64_t periodNs = 0)
{
	return ui::SeriesSpec{.token = token, .use = ui::SeriesUse::Graph, .periodNs = periodNs};
}

/// Pushes a Double point.
void PushDouble_(ui::SeriesBuffer& buffer, const int64_t timestampNs, const double value)
{
	buffer.Push(timestampNs, ui::SeriesKind::Double, std::bit_cast<std::uint64_t>(value));
}
} // namespace

TEST_CASE("Series buffers size from the window and period, prune by time, and report stats", "[unit][ci][ui]")
{
	SECTION("capacity formulas")
	{
		CHECK(ui::SeriesBuffer::CapacityFor(ui::SeriesSpec{.use = ui::SeriesUse::Readout}, 5000) == 1);
		// Polled: ceil(window / period) + 1.
		CHECK(ui::SeriesBuffer::CapacityFor(GraphSpec_("p", 100'000'000), 5000) == 51);
		CHECK(ui::SeriesBuffer::CapacityFor(GraphSpec_("p", 300'000'000), 1000) == 5);
		// Event driven: window seconds times the rate ceiling.
		CHECK(ui::SeriesBuffer::CapacityFor(GraphSpec_("e"), 5000) == 5000);
		CHECK(ui::SeriesBuffer::CapacityFor(GraphSpec_("e"), 1000) == 1000);
	}
	SECTION("a readout keeps only the newest point")
	{
		ui::SeriesBuffer buffer(ui::SeriesSpec{.token = "r", .use = ui::SeriesUse::Readout});
		CHECK_FALSE(buffer.Stats().newest);
		PushDouble_(buffer, 10, 1.5);
		PushDouble_(buffer, 20, 2.5);
		ui::SeriesBufferStats stats = buffer.Stats();
		CHECK(stats.capacity == 1);
		CHECK(stats.size == 1);
		CHECK(stats.dropped == 1);
		CHECK(stats.newest == 2.5);
		buffer.PushMissing(30);
		stats = buffer.Stats();
		CHECK(stats.missing == 1);
		CHECK_FALSE(stats.newest);
		CHECK_FALSE(stats.min);
	}
	SECTION("graph prunes older than newest minus the window and enforces capacity")
	{
		ui::SeriesBuffer buffer(GraphSpec_("g", 100'000'000), 1000);
		for (int i = 0; i <= 30; ++i) {
			PushDouble_(buffer, i * 100'000'000ll, (double)i);
		}
		ui::SeriesBufferStats stats = buffer.Stats();
		CHECK(stats.capacity == 11);
		CHECK(stats.size == 11);
		CHECK(stats.firstNs == 2'000'000'000);
		CHECK(stats.lastNs == 3'000'000'000);
		CHECK(stats.dropped == 20);
		CHECK(stats.min == 20.0);
		CHECK(stats.max == 30.0);
		CHECK(stats.newest == 30.0);

		// Shrinking the window re-prunes; clearing keeps the counters running.
		buffer.SetWindowMs(500);
		stats = buffer.Stats();
		CHECK(stats.size == 6);
		CHECK(stats.firstNs == 2'500'000'000);
		const uint64_t generation = stats.generation;
		buffer.Clear();
		CHECK(buffer.Stats().size == 0);
		CHECK(buffer.Stats().generation > generation);
	}
	SECTION("typed points convert for display and snapshots carry missing marks")
	{
		ui::SeriesBuffer buffer(GraphSpec_("t"), 5000);
		buffer.Push(1, ui::SeriesKind::Int64, (uint64_t)(int64_t)-3);
		buffer.Push(2, ui::SeriesKind::UInt64, 7);
		buffer.Push(3, ui::SeriesKind::Bool, 1);
		buffer.PushMissing(4);
		const ui::SeriesSnapshot snapshot = buffer.Snapshot();
		REQUIRE(snapshot.points.size() == 4);
		CHECK(ui::SeriesPointAsDouble(snapshot.points[0]) == -3.0);
		CHECK(ui::SeriesPointAsDouble(snapshot.points[1]) == 7.0);
		CHECK(ui::SeriesPointAsDouble(snapshot.points[2]) == 1.0);
		CHECK(snapshot.points[3].missing);
		CHECK(snapshot.stats.min == -3.0);
		CHECK(snapshot.stats.max == 7.0);
		CHECK_FALSE(snapshot.Newest());
	}
}

TEST_CASE("Plot draws every bound series on one time axis in its own color", "[unit][ci][ui]")
{
	// Raw points every 10 ms up to 90 ms; the average every 20 ms up to 80 ms. The shared right edge is 90 ms.
	ui::SeriesBuffer rawBuffer(GraphSpec_("frame_time_raw"), 5000);
	ui::SeriesBuffer avgBuffer(GraphSpec_("frame_time_avg"), 5000);
	for (int i = 0; i < 10; ++i) {
		PushDouble_(rawBuffer, i * 10'000'000ll, 10.0);
	}
	for (int i = 0; i < 5; ++i) {
		PushDouble_(avgBuffer, i * 20'000'000ll, 12.0);
	}
	ui::SeriesFrame metrics;
	metrics.Add(rawBuffer.Snapshot());
	metrics.Add(avgBuffer.Snapshot());

	const ui::Plot plot(
		"t.plot", ui::MetricId::FrameTime,
		std::vector<ui::PlotBinding>{{.seriesToken = "frame_time_raw"},
									 {.seriesToken = "frame_time_avg", .color = ui::StyleToken::PlotAverageLine}});
	ui::UiState state;
	const ui::UiStateSnapshot snapshot{.state = state, .generation = 1};
	RecordingBackend_ backend;
	const std::vector<ui::SemanticNode> nodes = RenderNodes_(plot, backend, snapshot, metrics);

	REQUIRE(backend.plotLines.size() == 2);
	CHECK(backend.plotLines[0].color == ui::StyleToken::PlotLine);
	CHECK(backend.plotLines[1].color == ui::StyleToken::PlotAverageLine);
	CHECK(backend.plotLines[0].points.size() == 10);
	CHECK(backend.plotLines[1].points.size() == 5);
	// The oldest raw point is 90 ms behind the shared right edge; the last average point sits 10 ms earlier.
	CHECK(backend.plotLines[0].points.front().x == Catch::Approx(1.0f - 90.0f / 5000.0f));
	CHECK(backend.plotLines[1].points.back().x == Catch::Approx(1.0f - 10.0f / 5000.0f));
	// The scale covers both lines.
	CHECK(backend.plotMin == Catch::Approx(10.0f));
	CHECK(backend.plotMax == Catch::Approx(12.0f));
	// The value text describes the first line only.
	REQUIRE(nodes.size() == 1);
	CHECK(nodes[0].value == "samples=10 min=10.00 max=10.00");
}

TEST_CASE("Components render through the backend and describe what they drew", "[unit][ci][ui]")
{
	std::vector<ui::ComponentPtr> rows;
	rows.push_back(std::make_unique<ui::Text>("t.title", "Title", ui::StyleToken::Header));
	rows.push_back(std::make_unique<ui::MetricReadout>("t.gpu", ui::MetricId::GpuUtil, "gpu_util"));
	rows.push_back(std::make_unique<ui::Plot>("t.plot", ui::MetricId::FrameTime,
											  std::vector<ui::PlotBinding>{{.seriesToken = "frame_time_raw"}}));
	rows.push_back(std::make_unique<ui::CustomComponent>(
		ui::CustomComponent::Declaration{.id = "t.custom", .label = "Custom", .units = "x"},
		[](ui::IUiBackend& backend, const ui::UiStateSnapshot& snapshot, std::string& value) {
			value = std::to_string(snapshot.generation);
			return backend.Text("t.custom", "gen " + value, ui::StyleToken::Muted);
		}));
	const ui::Conditional root(
		"t.root", "Visible", [](const ui::UiState& state) { return state.overlayVisible; },
		std::make_unique<ui::Panel>("t.main", "Main", std::move(rows)));

	ui::SeriesBuffer gpuBuffer(ui::SeriesSpec{.token = "gpu_util", .use = ui::SeriesUse::Readout});
	PushDouble_(gpuBuffer, 1, 47.6);
	ui::SeriesBuffer plotBuffer(GraphSpec_("frame_time_raw"), 5000);
	for (int i = 0; i < 200; ++i) {
		if (i == 150) {
			plotBuffer.PushMissing(i * 10'000'000ll);
		} else {
			PushDouble_(plotBuffer, i * 10'000'000ll, 8.0 + (double)(i % 3));
		}
	}
	ui::SeriesFrame metrics;
	metrics.Add(gpuBuffer.Snapshot());
	metrics.Add(plotBuffer.Snapshot());
	ui::UiState state;
	// The fixed graph window (5 s) spans every point, ending at the newest (1.99 s): 200 points, one missing.
	const ui::UiStateSnapshot snapshot{.state = state, .generation = 9};

	RecordingBackend_ backend;
	const std::vector<ui::SemanticNode> nodes = RenderNodes_(root, backend, snapshot, metrics);

	// Plots draw the fixed graph window.
	CHECK(backend.calls == std::vector<std::string>{"begin:t.main", "text:t.title:Title", "text:t.gpu:GPU        48 %",
													"plot:t.plot:200:1", "text:t.custom:gen 9", "end"});

	REQUIRE(nodes.size() == 6);
	CHECK(nodes[0].id == "t.root");
	CHECK(nodes[0].parent.empty());
	CHECK(nodes[0].value == "shown");
	CHECK(nodes[1].id == "t.main");
	CHECK(nodes[1].parent == "t.root");
	CHECK(nodes[1].role == ui::Role::Window);
	CHECK(nodes[1].bounds.width == 100.0f);
	for (std::size_t i = 2; i < nodes.size(); ++i) {
		CHECK(nodes[i].parent == "t.main");
	}
	const ui::SemanticNode* gpu = Find_(nodes, "t.gpu");
	REQUIRE(gpu);
	CHECK(gpu->role == ui::Role::Readout);
	CHECK(gpu->label == "GPU");
	CHECK(gpu->value == "48");
	CHECK(gpu->units == "%");
	CHECK((gpu->flags & ui::kNodeVisible) != 0);
	CHECK(gpu->testItemId == 7);
	const ui::SemanticNode* plot = Find_(nodes, "t.plot");
	REQUIRE(plot);
	CHECK(plot->value == "samples=199 min=8.00 max=10.00");
	const ui::SemanticNode* custom = Find_(nodes, "t.custom");
	REQUIRE(custom);
	CHECK(custom->role == ui::Role::Custom);
	CHECK(custom->value == "9");

	// A false condition describes itself as hidden and skips its subtree.
	state.overlayVisible = false;
	RecordingBackend_ hiddenBackend;
	const std::vector<ui::SemanticNode> hidden =
		RenderNodes_(root, hiddenBackend, ui::UiStateSnapshot{.state = state}, metrics);
	CHECK(hiddenBackend.calls.empty());
	REQUIRE(hidden.size() == 1);
	CHECK(hidden[0].value == "hidden");
	CHECK((hidden[0].flags & ui::kNodeVisible) == 0);
}

TEST_CASE("ImGui backend renders a component tree headlessly with stable item ids", "[unit][ci][ui]")
{
	std::vector<ui::ComponentPtr> rows;
	rows.push_back(std::make_unique<ui::Text>("b.title", "PresentMon", ui::StyleToken::Header));
	rows.push_back(std::make_unique<ui::MetricReadout>("b.fps", ui::MetricId::Fps, "fps"));
	rows.push_back(std::make_unique<ui::Plot>("b.plot", ui::MetricId::Fps,
											  std::vector<ui::PlotBinding>{{.seriesToken = "fps_graph"}}));
	const ui::Panel root("b.main", "Main", std::move(rows));
	ui::SeriesBuffer fpsBuffer(GraphSpec_("fps_graph"), 5000);
	for (int i = 0; i < 20; ++i) {
		PushDouble_(fpsBuffer, i * 10'000'000ll, 100.0 + (double)i);
	}
	ui::SeriesBuffer fpsReadout(ui::SeriesSpec{.token = "fps", .use = ui::SeriesUse::Readout});
	PushDouble_(fpsReadout, 1, 119.0);
	ui::SeriesFrame metrics;
	metrics.Add(fpsReadout.Snapshot());
	metrics.Add(fpsBuffer.Snapshot());

	ui::ImGuiBackend backend;
	REQUIRE(backend.Fonts().Width() > 0);
	REQUIRE(backend.Fonts().AlphaPixels().size() == (std::size_t)backend.Fonts().Width() * backend.Fonts().Height());
	RecordingAdapter_ adapter;
	backend.SetTestAutomationAdapter(&adapter);
	const ui::UiStateSnapshot snapshot{.generation = 4};
	const ui::FrameRequest request{.width = 1280, .height = 720, .deltaSeconds = 1.0f / 120.0f};

	// ImGui hides auto-resizing windows on their first frame while measuring them.
	CHECK(backend.RenderFrame(root, snapshot, metrics, request).vertexCount == 0);
	const ui::FrameOutput output = backend.RenderFrame(root, snapshot, metrics, request);
	REQUIRE(output.drawData != nullptr);
	CHECK(output.vertexCount > 0);
	CHECK(output.drawData->DisplaySize.x == 1280.0f);
	CHECK(output.drawData->CmdLists[0]->CmdBuffer[0].GetTexID() == (ImTextureID)1);
	CHECK(ImGui::GetCurrentContext() == nullptr);

	REQUIRE(output.nodes.size() == 4);
	const ui::SemanticNode& panel = output.nodes[0];
	CHECK(panel.bounds.x == 16.0f);
	CHECK(panel.bounds.width > 0.0f);
	CHECK(panel.bounds.width < 640.0f);
	for (std::size_t i = 1; i < output.nodes.size(); ++i) {
		const ui::SemanticNode& node = output.nodes[i];
		CHECK((node.flags & ui::kNodeVisible) != 0);
		CHECK(node.bounds.height > 0.0f);
		// Children lie inside the panel.
		CHECK(node.bounds.x >= panel.bounds.x);
		CHECK(node.bounds.y >= panel.bounds.y);
		CHECK(node.bounds.x + node.bounds.width <= panel.bounds.x + panel.bounds.width);
		CHECK(node.testItemId != 0);
	}
	CHECK(Find_(output.nodes, "b.fps")->value == "119.0");

	REQUIRE(adapter.frames.size() == 2);
	CHECK(adapter.generations == std::vector<uint64_t>{4, 4});
	for (std::size_t i = 0; i < output.nodes.size(); ++i) {
		CHECK(adapter.frames[0][i].testItemId == adapter.frames[1][i].testItemId);
	}
}
