// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::pb2 {
/// Advances a pacing deadline while preserving cadence across an isolated late frame.
/// A miss of at least one additional interval resets the cadence to the current time.
[[nodiscard]] int64_t AdvanceIntervalDeadline(int64_t previousDeadlineNs, int64_t nowNs, int64_t intervalNs);

/// Next pacing deadline for a frame whose interval is lengthened by extraNs (a spike frame).
/// Later deadlines continue from the lengthened one, so the cadence re-anchors after the spike.
[[nodiscard]] int64_t NextPacingDeadlineNs(int64_t previousDeadlineNs, int64_t nowNs, int64_t intervalNs,
										   int64_t extraNs);

/// Periodic spike schedule. Returns true when nowNs has reached nextSpikeNs and moves nextSpikeNs to the
/// first boundary after nowNs, so boundaries missed during a stall are skipped rather than queued.
[[nodiscard]] bool TakeDueSpike(int64_t nowNs, int64_t periodNs, int64_t& nextSpikeNs);

/// Absolute-interval frame pacer (nanosleep + optional spin, or coarse sleep).
class IntervalWaiter
{
public:
	/// Constructs a waiter for the given interval; intervalSec <= 0 disables waiting.
	explicit IntervalWaiter(double intervalSec, bool coarse = false);

	/// Blocks until the next interval boundary relative to the previous Wait.
	void Wait();

	/// Lengthens only the next interval by extraNs (a spike frame); accumulates until the next Wait.
	void ExtendNext(int64_t extraNs);
private:
	/// Target interval in seconds; non-positive values disable pacing.
	double intervalSec_ = 0.0;
	/// Selects coarse sleep instead of nanosleep followed by a short spin.
	bool coarse_ = false;
	/// True after the first deadline has been established.
	bool hasDeadline_ = false;
	/// Current absolute monotonic deadline in nanoseconds.
	int64_t nextDeadlineNs_ = 0;
	/// Extra nanoseconds added to the next deadline by ExtendNext; cleared by the next Wait.
	int64_t pendingExtraNs_ = 0;
};
} // namespace pmon::lin::pb2
