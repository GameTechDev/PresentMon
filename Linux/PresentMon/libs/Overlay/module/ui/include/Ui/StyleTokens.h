// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace pmon::lin::ui {
/// Linear RGBA color in [0, 1].
struct Rgba
{
	/// Red.
	float r = 1.0f;
	/// Green.
	float g = 1.0f;
	/// Blue.
	float b = 1.0f;
	/// Alpha.
	float a = 1.0f;
};

/// Semantic color roles components reference instead of concrete colors.
enum class StyleToken : uint8_t
{
	Text,
	Header,
	Value,
	Muted,
	PlotLine,
	PanelBackground,
	PlotAverageLine,
};

/// Number of StyleToken values.
inline constexpr std::size_t kStyleTokenCount = 7;

/// Stable token name of `token` (semantic nodes).
[[nodiscard]] const char* StyleTokenName(StyleToken token);

/// Every concrete style value; backends apply it uniformly to the whole tree.
struct StyleSheet
{
	/// Colors indexed by StyleToken.
	std::array<Rgba, kStyleTokenCount> colors{};
	/// Panel offset from the top-left output corner, in pixels.
	float panelMargin = 16.0f;
	/// Panel corner radius, in pixels.
	float windowRounding = 6.0f;
	/// Panel inner padding (x, y), in pixels.
	std::array<float, 2> windowPadding{12.0f, 10.0f};
	/// Spacing between items (x, y), in pixels.
	std::array<float, 2> itemSpacing{8.0f, 4.0f};
	/// Plot size (width, height), in pixels.
	std::array<float, 2> plotSize{220.0f, 40.0f};

	/// Color of `token`.
	[[nodiscard]] const Rgba& Color(const StyleToken token) const { return colors[(std::size_t)token]; }
};

/// The overlay style values.
[[nodiscard]] StyleSheet ResolveStyle();
} // namespace pmon::lin::ui
