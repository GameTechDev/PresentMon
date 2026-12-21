// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/Semantic.h>

#include <CommonUtilities/diag/LogFields.h>

#include <array>
#include <format>
#include <stdexcept>
#include <utility>

namespace pmon::lin::ui {
const char* RoleToken(const Role role)
{
	switch (role) {
	case Role::Window:
		return "window";
	case Role::Text:
		return "text";
	case Role::Readout:
		return "readout";
	case Role::Plot:
		return "plot";
	case Role::Conditional:
		return "conditional";
	case Role::Custom:
		return "custom";
	}
	return "unknown";
}

std::vector<std::string> NodeFlagTokens(const uint32_t flags)
{
	static constexpr std::array<std::pair<uint32_t, const char*>, 5> kTokens{{
		{kNodeVisible, "visible"},
		{kNodeEnabled, "enabled"},
		{kNodeFocused, "focused"},
		{kNodeHovered, "hovered"},
		{kNodeActive, "active"},
	}};
	std::vector<std::string> tokens;
	for (const auto& entry : kTokens) {
		if ((flags & entry.first) != 0) {
			tokens.emplace_back(entry.second);
		}
	}
	return tokens;
}

std::string FormatSemanticTreeJson(const SemanticTree& tree)
{
	const auto quoted = [](const std::string& text) {
		std::string out = "\"";
		util::diag::AppendJsonEscaped(out, text);
		out += '"';
		return out;
	};
	const auto list = [&](const std::vector<std::string>& items) {
		std::string out = "[";
		for (std::size_t i = 0; i < items.size(); ++i) {
			out += (i > 0 ? "," : "") + quoted(items[i]);
		}
		return out + "]";
	};
	std::string json =
		std::format("{{\"schema\":\"pmon.ui_tree\",\"schema_version\":1,\"generation\":{},\"surface_id\":{},"
					"\"present_serial\":{},\"frame_ns\":{},\"nodes\":[",
					tree.generation, tree.surfaceId, tree.presentSerial, tree.frameNs);
	for (std::size_t i = 0; i < tree.nodes.size(); ++i) {
		const SemanticNode& node = tree.nodes[i];
		json += std::format("{}{{\"id\":{},\"parent\":{},\"role\":\"{}\",\"label\":{},\"value\":{},\"units\":{},"
							"\"style\":{},\"bounds\":{{\"x\":{},\"y\":{},\"width\":{},\"height\":{}}},"
							"\"flags\":{},\"test_item_id\":{}}}",
							i > 0 ? "," : "", quoted(node.id), quoted(node.parent), RoleToken(node.role),
							quoted(node.label), quoted(node.value), quoted(node.units),
							quoted(node.style), node.bounds.x, node.bounds.y, node.bounds.width, node.bounds.height,
							list(NodeFlagTokens(node.flags)), node.testItemId);
	}
	return json + "]}";
}

std::size_t SemanticNodeWriter::Open(SemanticNode node)
{
	Leaf(std::move(node));
	open_.push_back(nodes_.size() - 1);
	return nodes_.size() - 1;
}

void SemanticNodeWriter::Close(const std::size_t index, const RenderedItem& item)
{
	if (open_.empty() || open_.back() != index) {
		throw std::logic_error("SemanticNodeWriter::Close out of order");
	}
	open_.pop_back();
	SemanticNode& node = nodes_[index];
	node.bounds = item.bounds;
	node.flags = item.flags;
	node.testItemId = item.testItemId;
}

void SemanticNodeWriter::Leaf(SemanticNode node)
{
	if (!open_.empty()) {
		node.parent = nodes_[open_.back()].id;
	}
	nodes_.push_back(std::move(node));
}

std::vector<SemanticNode> SemanticNodeWriter::Take()
{
	open_.clear();
	return std::exchange(nodes_, {});
}
} // namespace pmon::lin::ui
