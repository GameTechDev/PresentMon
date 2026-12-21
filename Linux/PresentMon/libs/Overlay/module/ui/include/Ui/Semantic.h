// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pmon::lin::ui {
/// Semantic role of a component.
enum class Role : uint8_t
{
	Window,
	Text,
	Readout,
	Plot,
	Conditional,
	Custom,
};

/// Stable token of `role`.
[[nodiscard]] const char* RoleToken(Role role);

/// SemanticNode::flags bit: rendered and not clipped away.
inline constexpr uint32_t kNodeVisible = 1u << 0;
/// SemanticNode::flags bit: enabled.
inline constexpr uint32_t kNodeEnabled = 1u << 1;
/// SemanticNode::flags bit: has keyboard focus.
inline constexpr uint32_t kNodeFocused = 1u << 2;
/// SemanticNode::flags bit: under the pointer.
inline constexpr uint32_t kNodeHovered = 1u << 3;
/// SemanticNode::flags bit: being interacted with.
inline constexpr uint32_t kNodeActive = 1u << 4;

/// Axis-aligned rectangle in output pixels (origin top-left).
struct Bounds
{
	/// Left edge.
	float x = 0.0f;
	/// Top edge.
	float y = 0.0f;
	/// Width.
	float width = 0.0f;
	/// Height.
	float height = 0.0f;
};

/// What a backend reports for one rendered item.
struct RenderedItem
{
	/// Item rectangle.
	Bounds bounds{};
	/// kNode* bits.
	uint32_t flags = kNodeVisible | kNodeEnabled;
	/// Backend item id derived from the component id (stable across frames; test automation key).
	uint32_t testItemId = 0;
};

/// One node of the semantic tree.
struct SemanticNode
{
	/// Stable component id.
	std::string id{};
	/// Parent component id; empty for the root.
	std::string parent{};
	/// Component role.
	Role role = Role::Custom;
	/// Human-readable label.
	std::string label{};
	/// Current value as displayed; empty when the role has none.
	std::string value{};
	/// Units of `value`; empty when unitless.
	std::string units{};
	/// Resolved style token name; empty when unstyled.
	std::string style{};
	/// Rendered rectangle; zero when not rendered.
	Bounds bounds{};
	/// kNode* bits.
	uint32_t flags = 0;
	/// See RenderedItem::testItemId; 0 when not rendered.
	uint32_t testItemId = 0;
};

/// One complete semantic tree, published once per rendered UI frame.
struct SemanticTree
{
	/// Store generation the frame rendered.
	uint64_t generation = 0;
	/// Surface the frame was rendered for.
	uint64_t surfaceId = 0;
	/// Present serial of that surface the frame belongs to.
	uint64_t presentSerial = 0;
	/// Monotonic time the frame was built.
	int64_t frameNs = 0;
	/// Nodes in depth-first order (parents precede children).
	std::vector<SemanticNode> nodes;
};

/// Stable tokens of the kNode* bits set in `flags` (`visible`, `enabled`, `focused`, `hovered`, `active`).
[[nodiscard]] std::vector<std::string> NodeFlagTokens(uint32_t flags);
/// `tree` as one JSON object (schema `pmon.ui_tree`): tree identity plus nodes in depth-first order.
[[nodiscard]] std::string FormatSemanticTreeJson(const SemanticTree& tree);

/** Collects one frame's nodes in depth-first order while components render. Open/Close bracket containers
 * (their bounds are known only after their children); Leaf adds a childless node. Parents come from the open
 * stack, so components never name their parent. */
class SemanticNodeWriter
{
public:
	/// Adds `node` under the innermost open container and opens it; returns its index for Close.
	std::size_t Open(SemanticNode node);
	/// Sets the rendered state of the container at `index` and closes it (must be the innermost open one).
	void Close(std::size_t index, const RenderedItem& item);
	/// Adds a closed `node` under the innermost open container.
	void Leaf(SemanticNode node);
	/// Returns the collected nodes and resets the writer.
	[[nodiscard]] std::vector<SemanticNode> Take();
private:
	/// Collected nodes.
	std::vector<SemanticNode> nodes_;
	/// Indices of open containers, innermost last.
	std::vector<std::size_t> open_;
};
} // namespace pmon::lin::ui
