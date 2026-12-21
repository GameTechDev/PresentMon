// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/backend/ImGuiBackend.h>

#include <Ui/StyleTokens.h>
#include <Ui/TestAutomation.h>

#include <imgui.h>

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace pmon::lin::ui {
namespace {
/// Lower bound for ImGui's frame delta (ImGui asserts on zero).
constexpr float kMinDeltaSeconds_ = 1.0e-4f;
/// Texture id every draw command carries; renderers bind their one font texture regardless.
constexpr uint64_t kFontTextureId_ = 1;
/// Panel flags: fixed, chrome-less, auto-sized, never steals input from the application.
constexpr ImGuiWindowFlags kPanelFlags_ = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
										  ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
										  ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;

/// Serializes every ImGui call in this module: ImGui keeps the current context in one process-wide pointer.
std::mutex gImGuiMutex_;

/// Creates a display-only context over `atlas` (no settings files, no logging, no input); caller holds the mutex.
ImGuiContext* CreateContext_(ImFontAtlas& atlas)
{
	ImGuiContext* context = ImGui::CreateContext(&atlas);
	ImGui::SetCurrentContext(context);
	ImGuiIO& io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.LogFilename = nullptr;
	ImGui::SetCurrentContext(nullptr);
	return context;
}

/// ImGui color of `rgba`.
ImVec4 ToImVec4_(const Rgba& rgba) { return ImVec4(rgba.r, rgba.g, rgba.b, rgba.a); }

/// Item rectangle of the last ImGui item.
Bounds LastItemBounds_()
{
	const ImVec2 min = ImGui::GetItemRectMin();
	const ImVec2 max = ImGui::GetItemRectMax();
	return Bounds{.x = min.x, .y = min.y, .width = max.x - min.x, .height = max.y - min.y};
}

/// Rendered state of the last ImGui item, keyed by `id`.
RenderedItem LastItem_(const std::string& id)
{
	uint32_t flags = kNodeEnabled;
	if (ImGui::IsItemVisible()) {
		flags |= kNodeVisible;
	}
	if (ImGui::IsItemHovered()) {
		flags |= kNodeHovered;
	}
	if (ImGui::IsItemActive()) {
		flags |= kNodeActive;
	}
	if (ImGui::IsItemFocused()) {
		flags |= kNodeFocused;
	}
	return RenderedItem{.bounds = LastItemBounds_(), .flags = flags, .testItemId = ImGui::GetID(id.c_str())};
}

/// IUiBackend over the current ImGui context, styled by one sheet; valid inside one NewFrame/Render pair.
class Primitives_ final : public IUiBackend
{
public:
	/// Primitives drawing with `sheet`.
	explicit Primitives_(const StyleSheet& sheet)
		: sheet_(sheet)
	{}

	void BeginPanel(const std::string& id) override
	{
		ImGui::SetNextWindowPos(ImVec2(sheet_.panelMargin, sheet_.panelMargin), ImGuiCond_Always);
		ImGui::SetNextWindowBgAlpha(sheet_.Color(StyleToken::PanelBackground).a);
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToImVec4_(sheet_.Color(StyleToken::PanelBackground)));
		ImGui::Begin(("##" + id).c_str(), nullptr, kPanelFlags_);
		ImGui::PopStyleColor();
		panelIds_.push_back(ImGui::GetID(id.c_str()));
	}

	RenderedItem EndPanel() override
	{
		const ImVec2 pos = ImGui::GetWindowPos();
		const ImVec2 size = ImGui::GetWindowSize();
		ImGui::End();
		const ImGuiID panelId = panelIds_.back();
		panelIds_.pop_back();
		return RenderedItem{
			.bounds = Bounds{.x = pos.x, .y = pos.y, .width = size.x, .height = size.y},
			.testItemId = panelId,
		};
	}

	RenderedItem Text(const std::string& id, const std::string& text, const StyleToken token) override
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToImVec4_(sheet_.Color(token)));
		ImGui::TextUnformatted(text.c_str());
		ImGui::PopStyleColor();
		return LastItem_(id);
	}

	RenderedItem Plot(const std::string& id, const std::span<const PlotLine> lines, const float minValue,
					  const float maxValue) override
	{
		const ImVec2 size(sheet_.plotSize[0], sheet_.plotSize[1]);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::Dummy(size);
		RenderedItem item = LastItem_(id);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const float range = std::max(maxValue - minValue, 1.0e-6f);
		const auto position = [&](const PlotPoint& point) {
			return ImVec2(origin.x + point.x * size.x, origin.y + size.y - (point.y - minValue) / range * size.y);
		};
		for (const PlotLine& line : lines) {
			const ImU32 color = ImGui::ColorConvertFloat4ToU32(ToImVec4_(sheet_.Color(line.color)));
			// Polyline runs are broken at missing points.
			std::vector<ImVec2> run;
			const auto flush = [&] {
				if (run.size() >= 2) {
					draw->AddPolyline(run.data(), (int)run.size(), color, ImDrawFlags_None, 1.0f);
				} else if (run.size() == 1) {
					draw->AddCircleFilled(run.front(), 1.0f, color);
				}
				run.clear();
			};
			for (const PlotPoint& point : line.points) {
				if (point.missing) {
					flush();
					continue;
				}
				run.push_back(position(point));
			}
			flush();
		}
		return item;
	}
private:
	/// Frame style.
	const StyleSheet& sheet_;
	/// Item ids of open panels, innermost last.
	std::vector<ImGuiID> panelIds_;
};
} // namespace

FontAtlas::FontAtlas(const float fontSizePixels)
	: atlas_(std::make_unique<ImFontAtlas>())
{
	ImFontConfig config;
	config.SizePixels = fontSizePixels;
	config.OversampleH = 2;
	config.OversampleV = 2;
	if (atlas_->AddFontDefault(&config) == nullptr) {
		throw std::runtime_error("ImGui AddFontDefault failed");
	}
	unsigned char* pixels = nullptr;
	int width = 0;
	int height = 0;
	atlas_->GetTexDataAsAlpha8(&pixels, &width, &height);
	if (pixels == nullptr || width <= 0 || height <= 0) {
		throw std::runtime_error("ImGui font atlas build failed");
	}
	atlas_->SetTexID((ImTextureID)kFontTextureId_);
	width_ = (uint32_t)width;
	height_ = (uint32_t)height;
	alphaPixels_ = std::span<const uint8_t>(pixels, (std::size_t)width_ * height_);
}

FontAtlas::~FontAtlas() = default;

ImGuiBackend::ImGuiBackend(const float fontSizePixels)
	: fonts_(fontSizePixels)
{
	const std::lock_guard lock(gImGuiMutex_);
	context_ = CreateContext_(fonts_.Atlas());
}

ImGuiBackend::~ImGuiBackend()
{
	const std::lock_guard lock(gImGuiMutex_);
	ImGui::DestroyContext(context_);
}

FrameOutput ImGuiBackend::RenderFrame(const IUiComponent& root, const UiStateSnapshot& snapshot,
									  const SeriesFrame& series, const FrameRequest& request)
{
	const StyleSheet sheet = ResolveStyle();
	SemanticNodeWriter writer;
	FrameOutput output;

	const std::lock_guard lock(gImGuiMutex_);
	ImGui::SetCurrentContext(context_);
	ImGuiIO& io = ImGui::GetIO();
	io.DisplaySize = ImVec2((float)request.width, (float)request.height);
	io.DeltaTime = std::max(request.deltaSeconds, kMinDeltaSeconds_);
	ImGuiStyle& style = ImGui::GetStyle();
	style.WindowRounding = sheet.windowRounding;
	style.WindowBorderSize = 0.0f;
	style.WindowPadding = ImVec2(sheet.windowPadding[0], sheet.windowPadding[1]);
	style.ItemSpacing = ImVec2(sheet.itemSpacing[0], sheet.itemSpacing[1]);

	ImGui::NewFrame();
	Primitives_ primitives(sheet);
	UiFrame frame{
		.backend = primitives,
		.snapshot = snapshot,
		.series = series,
		.writer = writer,
	};
	try {
		root.Render(frame);
	} catch (...) {
		// A frame abandoned mid-window cannot be ended cleanly; start over with a fresh context.
		ImGui::DestroyContext(context_);
		context_ = CreateContext_(fonts_.Atlas());
		throw;
	}
	ImGui::Render();
	output.drawData = ImGui::GetDrawData();
	output.vertexCount = output.drawData != nullptr ? (uint32_t)output.drawData->TotalVtxCount : 0;
	output.nodes = writer.Take();
	if (adapter_ != nullptr) {
		adapter_->OnFrame(output.nodes, snapshot.generation);
	}
	ImGui::SetCurrentContext(nullptr);
	return output;
}
} // namespace pmon::lin::ui
