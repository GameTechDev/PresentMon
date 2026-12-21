// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/StyleTokens.h>

namespace pmon::lin::ui {
const char* StyleTokenName(const StyleToken token)
{
	switch (token) {
	case StyleToken::Text:
		return "text";
	case StyleToken::Header:
		return "header";
	case StyleToken::Value:
		return "value";
	case StyleToken::Muted:
		return "muted";
	case StyleToken::PlotLine:
		return "plot_line";
	case StyleToken::PanelBackground:
		return "panel_background";
	case StyleToken::PlotAverageLine:
		return "plot_average_line";
	}
	return "unknown";
}

StyleSheet ResolveStyle()
{
	StyleSheet sheet;
	auto set = [&](const StyleToken token, const Rgba color) { sheet.colors[(std::size_t)token] = color; };
	set(StyleToken::Text, {1.0f, 1.0f, 1.0f, 1.0f});
	set(StyleToken::Header, {0.45f, 0.80f, 1.00f, 1.0f});
	set(StyleToken::Value, {1.0f, 1.0f, 1.0f, 1.0f});
	set(StyleToken::Muted, {0.60f, 0.60f, 0.60f, 1.0f});
	set(StyleToken::PlotLine, {0.45f, 0.80f, 1.00f, 1.0f});
	set(StyleToken::PanelBackground, {0.06f, 0.06f, 0.06f, 0.55f});
	set(StyleToken::PlotAverageLine, {1.00f, 0.70f, 0.25f, 1.0f});
	return sheet;
}
} // namespace pmon::lin::ui
