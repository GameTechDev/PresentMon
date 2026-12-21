// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/UiStore.h>

namespace pmon::lin::ui {
bool UiStore::SetVisible(const bool visible)
{
	if (state_.overlayVisible == visible) {
		return false;
	}
	state_.overlayVisible = visible;
	generation_.store(Generation() + 1, std::memory_order_release);
	return true;
}

UiStateSnapshot UiStore::Snapshot() const { return UiStateSnapshot{.state = state_, .generation = Generation()}; }
} // namespace pmon::lin::ui
