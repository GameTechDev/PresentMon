// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/Components.h>

#include <format>
#include <utility>

namespace pmon::lin::ui {
namespace {
/// Hidden-node flags: described but not rendered.
constexpr uint32_t kHiddenFlags_ = kNodeEnabled;

/// Copies rendered state into `node`.
SemanticNode Rendered_(SemanticNode node, const RenderedItem& item)
{
	node.bounds = item.bounds;
	node.flags = item.flags;
	node.testItemId = item.testItemId;
	return node;
}
} // namespace

Panel::Panel(std::string id, std::string title, std::vector<ComponentPtr> children)
	: id_(std::move(id))
	, title_(std::move(title))
	, children_(std::move(children))
{}

void Panel::Render(UiFrame& frame) const
{
	const std::size_t index = frame.writer.Open(SemanticNode{
		.id = id_,
		.role = Role::Window,
		.label = title_,
		.style = StyleTokenName(StyleToken::PanelBackground),
	});
	frame.backend.BeginPanel(id_);
	for (const ComponentPtr& child : children_) {
		child->Render(frame);
	}
	frame.writer.Close(index, frame.backend.EndPanel());
}

Text::Text(std::string id, std::string text, const StyleToken token)
	: id_(std::move(id))
	, text_(std::move(text))
	, token_(token)
{}

void Text::Render(UiFrame& frame) const
{
	const RenderedItem item = frame.backend.Text(id_, text_, token_);
	frame.writer.Leaf(Rendered_(
		SemanticNode{.id = id_, .role = Role::Text, .label = text_, .value = text_, .style = StyleTokenName(token_)},
		item));
}

MetricReadout::MetricReadout(std::string id, const MetricId metric, std::string seriesToken)
	: id_(std::move(id))
	, metric_(metric)
	, seriesToken_(std::move(seriesToken))
{}

void MetricReadout::Render(UiFrame& frame) const
{
	const MetricInfo& info = DescribeMetric(metric_);
	const SeriesSnapshot* series = frame.series.Find(seriesToken_);
	const std::optional<double> latest = series != nullptr ? series->Newest() : std::nullopt;
	const std::string value = latest ? std::format("{:.{}f}", *latest, info.precision) : "NA";
	SemanticNode node{
		.id = id_,
		.role = Role::Readout,
		.label = info.label,
		.value = value,
		.units = latest ? info.units : "",
		.style = StyleTokenName(StyleToken::Value),
	};
	const std::string line = std::format("{:<11}{}", info.label, node.units.empty() ? value : value + " " + node.units);
	frame.writer.Leaf(Rendered_(std::move(node), frame.backend.Text(id_, line, StyleToken::Value)));
}

Plot::Plot(std::string id, const MetricId metric, std::vector<PlotBinding> lines)
	: id_(std::move(id))
	, metric_(metric)
	, lines_(std::move(lines))
{}

void Plot::Render(UiFrame& frame) const
{
	const MetricInfo& info = DescribeMetric(metric_);
	// Every line shares one time axis: the window ends at the newest point across the bound series.
	std::vector<const SeriesSnapshot*> sources;
	sources.reserve(lines_.size());
	bool haveRight = false;
	double rightNs = 0.0;
	for (const PlotBinding& binding : lines_) {
		const SeriesSnapshot* series = frame.series.Find(binding.seriesToken);
		if (series == nullptr || series->points.empty()) {
			sources.push_back(nullptr);
			continue;
		}
		sources.push_back(series);
		const double newestNs = (double)series->points.back().timestampNs;
		rightNs = haveRight ? std::max(rightNs, newestNs) : newestNs;
		haveRight = true;
	}

	// The range covers every line (scaling); the value text describes the first line only.
	const double windowNs = (double)kGraphWindowMs * 1.0e6;
	std::vector<PlotLine> lines;
	lines.reserve(lines_.size());
	float rangeMin = 0.0f;
	float rangeMax = 0.0f;
	bool rangeAny = false;
	std::size_t valueCount = 0;
	float valueMin = 0.0f;
	float valueMax = 0.0f;
	for (std::size_t i = 0; i < lines_.size(); ++i) {
		PlotLine line{.points = {}, .color = lines_[i].color};
		if (const SeriesSnapshot* series = sources[i]) {
			line.points.reserve(series->points.size());
			for (const SeriesPointValue& point : series->points) {
				const double x = 1.0 - (rightNs - (double)point.timestampNs) / windowNs;
				if (x < 0.0) {
					continue;
				}
				const float y = (float)SeriesPointAsDouble(point);
				line.points.push_back(PlotPoint{.x = (float)x, .y = y, .missing = point.missing});
				if (point.missing) {
					continue;
				}
				rangeMin = rangeAny ? std::min(rangeMin, y) : y;
				rangeMax = rangeAny ? std::max(rangeMax, y) : y;
				rangeAny = true;
				if (i == 0) {
					valueMin = valueCount == 0 ? y : std::min(valueMin, y);
					valueMax = valueCount == 0 ? y : std::max(valueMax, y);
					++valueCount;
				}
			}
		}
		lines.push_back(std::move(line));
	}

	SemanticNode node{
		.id = id_,
		.role = Role::Plot,
		.label = info.label,
		.value = valueCount == 0 ? "samples=0"
								 : std::format("samples={} min={:.{}f} max={:.{}f}", valueCount, valueMin,
											   info.precision, valueMax, info.precision),
		.units = info.units,
		.style = StyleTokenName(StyleToken::PlotLine),
	};
	// Pad flat lines so the plot never divides by a zero range.
	const float pad = rangeMax > rangeMin ? 0.0f : 1.0f;
	frame.writer.Leaf(Rendered_(std::move(node), frame.backend.Plot(id_, lines, rangeMin - pad, rangeMax + pad)));
}

Conditional::Conditional(std::string id, std::string label, Predicate predicate, ComponentPtr child)
	: id_(std::move(id))
	, label_(std::move(label))
	, predicate_(std::move(predicate))
	, child_(std::move(child))
{}

void Conditional::Render(UiFrame& frame) const
{
	const bool shown = predicate_(frame.snapshot.state);
	const std::size_t index = frame.writer.Open(SemanticNode{
		.id = id_,
		.role = Role::Conditional,
		.label = label_,
		.value = shown ? "shown" : "hidden",
	});
	if (shown) {
		child_->Render(frame);
	}
	// A conditional draws nothing itself; it is visible exactly when its content is.
	frame.writer.Close(index, RenderedItem{.flags = shown ? kNodeVisible | kNodeEnabled : kHiddenFlags_});
}

CustomComponent::CustomComponent(Declaration declaration, RenderFn render)
	: declaration_(std::move(declaration))
	, render_(std::move(render))
{}

void CustomComponent::Render(UiFrame& frame) const
{
	std::string value;
	const RenderedItem item = render_(frame.backend, frame.snapshot, value);
	frame.writer.Leaf(Rendered_(
		SemanticNode{
			.id = declaration_.id,
			.role = Role::Custom,
			.label = declaration_.label,
			.value = std::move(value),
			.units = declaration_.units,
		},
		item));
}
} // namespace pmon::lin::ui
