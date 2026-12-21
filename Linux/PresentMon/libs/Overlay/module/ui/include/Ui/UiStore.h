// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>
#include <cstdint>

namespace pmon::lin::ui {
/// Time span shown by plots and kept by series buffers, in milliseconds.
inline constexpr uint32_t kGraphWindowMs = 5000;

/// Complete UI state.
struct UiState
{
	/// Whether the panel is shown.
	bool overlayVisible = true;

	/// Field-wise equality.
	bool operator==(const UiState&) const = default;
};

/// Immutable view of one committed generation.
struct UiStateSnapshot
{
	/// State at `generation`.
	UiState state{};
	/// Generation the state belongs to (0 before the first commit).
	uint64_t generation = 0;
};

/** Single source of truth for UI state. Each change commits at most one new generation, so no reader sees a
 * partial change. Owned by one thread (the UI frame); Generation() may be read from any thread. */
class UiStore
{
public:
	/// Creates the default state at generation 0.
	UiStore() = default;

	/// Shows or hides the panel; returns true when this committed a new generation (false when unchanged).
	bool SetVisible(bool visible);
	/// Current state and generation.
	[[nodiscard]] UiStateSnapshot Snapshot() const;
	/// Committed generation (any thread).
	[[nodiscard]] uint64_t Generation() const { return generation_.load(std::memory_order_acquire); }
private:
	/// Committed state.
	UiState state_{};
	/// Committed generation.
	std::atomic<uint64_t> generation_{0};
};
} // namespace pmon::lin::ui
