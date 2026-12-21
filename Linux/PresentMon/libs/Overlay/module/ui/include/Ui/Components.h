// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ui/Metrics.h>
#include <Ui/Semantic.h>
#include <Ui/SeriesBuffer.h>
#include <Ui/StyleTokens.h>
#include <Ui/UiStore.h>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace pmon::lin::ui {
/// One plotted point: `x` in [0, 1] across the time window (0 = oldest edge), `y` in the series' display units.
struct PlotPoint
{
	/// Horizontal position across the window.
	float x = 0.0f;
	/// Value; meaningless when `missing`.
	float y = 0.0f;
	/// True when the source had no value; the line breaks here.
	bool missing = false;
};

/// One drawn line of a plot: its points over the window and the style token that colors it.
struct PlotLine
{
	/// Points of the line, oldest first.
	std::vector<PlotPoint> points;
	/// Color role of the line.
	StyleToken color = StyleToken::PlotLine;
};

/** Drawing primitives components render through. The only place product UI meets the immediate-mode
 * library; each primitive returns the rendered item's bounds and status. Calls happen inside one frame. */
class IUiBackend
{
public:
	virtual ~IUiBackend() = default;
	/// Opens a fixed, auto-sized panel at the top-left of the output.
	virtual void BeginPanel(const std::string& id) = 0;
	/// Closes the innermost panel and reports its rectangle.
	virtual RenderedItem EndPanel() = 0;
	/// One line of text in `token`'s color.
	virtual RenderedItem Text(const std::string& id, const std::string& text, StyleToken token) = 0;
	/// Time-series lines scaled to [`minValue`, `maxValue`], drawn in order; missing points leave gaps.
	virtual RenderedItem Plot(const std::string& id, std::span<const PlotLine> lines, float minValue,
							  float maxValue) = 0;
};

/// Everything one component render sees.
struct UiFrame
{
	/// Drawing primitives.
	IUiBackend& backend;
	/// Immutable state of this frame.
	const UiStateSnapshot& snapshot;
	/// Series snapshots of this frame, found by token.
	const SeriesFrame& series;
	/// Semantic output.
	SemanticNodeWriter& writer;
};

/** Retained component: a stable id and role, rendered from the frame snapshot and bounded data sources. It owns
 * no mutable application state; Render writes exactly the semantic nodes of what it drew (or chose to hide). */
class IUiComponent
{
public:
	virtual ~IUiComponent() = default;
	/// Stable component id.
	[[nodiscard]] virtual const std::string& Id() const = 0;
	/// Renders through `frame.backend` and records semantic nodes.
	virtual void Render(UiFrame& frame) const = 0;
};

/// Owned component.
using ComponentPtr = std::unique_ptr<IUiComponent>;

/// Fixed panel with children rendered in order.
class Panel final : public IUiComponent
{
public:
	/// Panel `id` titled `title` (semantic label; the panel has no title bar).
	Panel(std::string id, std::string title, std::vector<ComponentPtr> children);
	[[nodiscard]] const std::string& Id() const override { return id_; }
	/// Renders the panel and its children.
	void Render(UiFrame& frame) const override;
private:
	/// Stable id.
	std::string id_;
	/// Semantic label.
	std::string title_;
	/// Children in render order.
	std::vector<ComponentPtr> children_;
};

/// Static text line.
class Text final : public IUiComponent
{
public:
	/// Text `id` showing `text` in `token`'s color.
	Text(std::string id, std::string text, StyleToken token = StyleToken::Text);
	[[nodiscard]] const std::string& Id() const override { return id_; }
	/// Renders the line.
	void Render(UiFrame& frame) const override;
private:
	/// Stable id.
	std::string id_;
	/// Shown text.
	std::string text_;
	/// Color role.
	StyleToken token_;
};

/// Newest value of the series bound by token ("NA" when unavailable); hidden while the metric is disabled.
class MetricReadout final : public IUiComponent
{
public:
	/// Readout `id` showing `metric`'s label and units over the series named `seriesToken`.
	MetricReadout(std::string id, MetricId metric, std::string seriesToken);
	[[nodiscard]] const std::string& Id() const override { return id_; }
	/// Renders "label  value units".
	void Render(UiFrame& frame) const override;
private:
	/// Stable id.
	std::string id_;
	/// Bound metric.
	MetricId metric_;
	/// Series token the readout binds to.
	std::string seriesToken_;
};

/// One series a plot draws: its token and the color of its line.
struct PlotBinding
{
	/// Series token the line binds to.
	std::string seriesToken;
	/// Color role of the line.
	StyleToken color = StyleToken::PlotLine;
};

/// Time-series plot of the window ending at the newest point across its bound series; hidden while the metric is
/// disabled. Lines are drawn in binding order, so later bindings draw on top.
class Plot final : public IUiComponent
{
public:
	/// Plot `id` with `metric`'s label and units over the series in `lines`; the first line gives the value.
	Plot(std::string id, MetricId metric, std::vector<PlotBinding> lines);
	[[nodiscard]] const std::string& Id() const override { return id_; }
	/// Renders the plot (value: sample count and range of the first line).
	void Render(UiFrame& frame) const override;
private:
	/// Stable id.
	std::string id_;
	/// Bound metric.
	MetricId metric_;
	/// Series bound to the plot, in draw order.
	std::vector<PlotBinding> lines_;
};

/// Renders its child only while a state predicate holds; the node itself is always described.
class Conditional final : public IUiComponent
{
public:
	/// Evaluates the condition.
	using Predicate = std::function<bool(const UiState& state)>;

	/// Conditional `id` labeled `label` over `child`.
	Conditional(std::string id, std::string label, Predicate predicate, ComponentPtr child);
	[[nodiscard]] const std::string& Id() const override { return id_; }
	/// Renders the child when the predicate holds.
	void Render(UiFrame& frame) const override;
private:
	/// Stable id.
	std::string id_;
	/// Label.
	std::string label_;
	/// Condition.
	Predicate predicate_;
	/// Guarded child.
	ComponentPtr child_;
};

/** Escape hatch for UI the primitives above do not cover. It must declare its semantic identity up front; its
 * render function only sees the backend and the frame snapshot and reports the displayed value, so the framework
 * still writes its node. */
class CustomComponent final : public IUiComponent
{
public:
	/// Draws the component; sets `value` to the displayed value.
	using RenderFn =
		std::function<RenderedItem(IUiBackend& backend, const UiStateSnapshot& snapshot, std::string& value)>;

	/// Declared semantic identity.
	struct Declaration
	{
		/// Stable id.
		std::string id{};
		/// Label.
		std::string label{};
		/// Units of the reported value.
		std::string units{};
	};

	/// Custom component with `declaration`, drawn by `render`.
	CustomComponent(Declaration declaration, RenderFn render);
	[[nodiscard]] const std::string& Id() const override { return declaration_.id; }
	/// Runs the render function and writes the declared node.
	void Render(UiFrame& frame) const override;
private:
	/// Declared identity.
	Declaration declaration_;
	/// Draw function.
	RenderFn render_;
};
} // namespace pmon::lin::ui
