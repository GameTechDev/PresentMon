// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ui/Semantic.h>

#include <cstdint>
#include <span>

namespace pmon::lin::ui {
/** Seam for a UI test-automation engine. The backend reports every rendered frame's semantic nodes, whose
 * `testItemId` is the backend's own item id for the component (stable across frames), so an engine can address
 * items by component id. ImGui Test Engine could plug in here; it is not a dependency, and only tests implement
 * this interface. Called on the UI thread inside the frame; implementations must not call back into the UI. */
class ITestAutomationAdapter
{
public:
	virtual ~ITestAutomationAdapter() = default;
	/// One rendered frame at store `generation`.
	virtual void OnFrame(std::span<const SemanticNode> nodes, uint64_t generation) = 0;
};
} // namespace pmon::lin::ui
