// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::pb2 {
/// Advances a pacing deadline while preserving cadence across an isolated late frame.
/// A miss of at least one additional interval resets the cadence to the current time.
[[nodiscard]] int64_t AdvanceIntervalDeadline(int64_t previousDeadlineNs, int64_t nowNs, int64_t intervalNs);

/// Absolute-interval frame pacer (nanosleep + optional spin, or coarse sleep).
class IntervalWaiter
{
public:
	/// Constructs a waiter for the given interval; intervalSec <= 0 disables waiting.
	explicit IntervalWaiter(double intervalSec, bool coarse = false);

	/// Blocks until the next interval boundary relative to the previous Wait.
	void Wait();
private:
	/// Target interval in seconds; non-positive values disable pacing.
	double intervalSec_ = 0.0;
	/// Selects coarse sleep instead of nanosleep followed by a short spin.
	bool coarse_ = false;
	/// True after the first deadline has been established.
	bool hasDeadline_ = false;
	/// Current absolute monotonic deadline in nanoseconds.
	int64_t nextDeadlineNs_ = 0;
};
} // namespace pmon::lin::pb2
