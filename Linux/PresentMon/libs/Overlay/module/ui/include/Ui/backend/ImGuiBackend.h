// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ui/Components.h>
#include <Ui/SeriesBuffer.h>
#include <Ui/Semantic.h>
#include <Ui/UiStore.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

struct ImDrawData;
struct ImFontAtlas;
struct ImGuiContext;

namespace pmon::lin::ui {
class ITestAutomationAdapter;

/// Baked font atlas of one ImGui backend. Renderers upload `AlphaPixels()` (one coverage byte per texel,
/// row-major) as an R8 texture; draw commands reference it with a constant texture id.
class FontAtlas
{
public:
	/// Bakes ImGui's default font at `fontSizePixels`; fully built on return. Throws on failure.
	explicit FontAtlas(float fontSizePixels);
	~FontAtlas();
	FontAtlas(const FontAtlas&) = delete;
	FontAtlas& operator=(const FontAtlas&) = delete;

	/// Underlying ImGui atlas (context creation).
	[[nodiscard]] ImFontAtlas& Atlas() { return *atlas_; }
	/// Coverage texels, `Width() * Height()` bytes; owned by the atlas.
	[[nodiscard]] std::span<const uint8_t> AlphaPixels() const { return alphaPixels_; }
	/// Width in texels.
	[[nodiscard]] uint32_t Width() const { return width_; }
	/// Height in texels.
	[[nodiscard]] uint32_t Height() const { return height_; }
private:
	/// Owned ImGui atlas.
	std::unique_ptr<ImFontAtlas> atlas_;
	/// View of the atlas-owned texels.
	std::span<const uint8_t> alphaPixels_;
	/// Width in texels.
	uint32_t width_ = 0;
	/// Height in texels.
	uint32_t height_ = 0;
};

/// Output size and frame delta for one UI frame.
struct FrameRequest
{
	/// Output width in pixels.
	uint32_t width = 0;
	/// Output height in pixels.
	uint32_t height = 0;
	/// Seconds since the previous frame (0 for the first).
	float deltaSeconds = 0.0f;
};

/// What one rendered UI frame produced.
struct FrameOutput
{
	/// ImGui draw data, valid until the next RenderFrame on the same backend.
	const ImDrawData* drawData = nullptr;
	/// Vertices in `drawData`; 0 when the frame drew nothing (hidden, or ImGui still measuring a new window).
	uint32_t vertexCount = 0;
	/// Semantic nodes in depth-first order.
	std::vector<SemanticNode> nodes;
};

/** ImGui adapter for the component framework: one display-only, input-less ImGui context with its own font atlas
 * and the style resolved from the frame's theme. RenderFrame renders a retained component tree through ImGui and
 * returns the draw data plus the frame's semantic nodes. Calls on all instances are serialized internally
 * (ImGui keeps its current context in one process-wide pointer). */
class ImGuiBackend
{
public:
	/// Default font size in pixels.
	static constexpr float kDefaultFontSizePixels = 20.0f;

	/// Creates the context and bakes its font atlas.
	explicit ImGuiBackend(float fontSizePixels = kDefaultFontSizePixels);
	~ImGuiBackend();
	ImGuiBackend(const ImGuiBackend&) = delete;
	ImGuiBackend& operator=(const ImGuiBackend&) = delete;

	/// Font atlas the renderer uploads.
	[[nodiscard]] const FontAtlas& Fonts() const { return fonts_; }
	/// Installs the test-automation adapter called after each frame (null removes it).
	void SetTestAutomationAdapter(ITestAutomationAdapter* adapter) { adapter_ = adapter; }
	/// Renders `root` for `request` from `snapshot` and `series`.
	[[nodiscard]] FrameOutput RenderFrame(const IUiComponent& root, const UiStateSnapshot& snapshot,
										  const SeriesFrame& series, const FrameRequest& request);
private:
	/// Baked fonts (outlive the context).
	FontAtlas fonts_;
	/// Owned ImGui context.
	ImGuiContext* context_ = nullptr;
	/// Optional automation adapter.
	ITestAutomationAdapter* adapter_ = nullptr;
};
} // namespace pmon::lin::ui
