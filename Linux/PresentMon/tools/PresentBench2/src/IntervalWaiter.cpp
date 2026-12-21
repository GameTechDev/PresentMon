// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/IntervalWaiter.h>

#include <CommonUtilities/MonotonicClock.h>

#include <cerrno>
#include <ctime>
#include <format>
#include <stdexcept>

namespace pmon::lin::pb2 {
using util::MonotonicNowNs;

namespace {
/// Sleeps until the absolute CLOCK_MONOTONIC deadline. Returns false when a signal interrupted the sleep, so the
/// caller returns to the frame loop, which re-checks quit, instead of sleeping on toward a deadline that a spike
/// frame may have pushed seconds away.
bool SleepUntilMonotonicNs(const int64_t deadlineNs)
{
	timespec ts{};
	ts.tv_sec = deadlineNs / 1'000'000'000;
	ts.tv_nsec = deadlineNs % 1'000'000'000;
	const int sleepError = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
	if (sleepError == EINTR) {
		return false;
	}
	if (sleepError != 0) {
		throw std::runtime_error(std::format("clock_nanosleep failed: error={}", sleepError));
	}
	return true;
}
} // namespace

int64_t AdvanceIntervalDeadline(int64_t previousDeadlineNs, int64_t nowNs, int64_t intervalNs)
{
	const int64_t nextDeadlineNs = previousDeadlineNs + intervalNs;
	if (nowNs - nextDeadlineNs >= intervalNs) {
		return nowNs;
	}
	return nextDeadlineNs;
}

int64_t NextPacingDeadlineNs(int64_t previousDeadlineNs, int64_t nowNs, int64_t intervalNs, int64_t extraNs)
{
	return AdvanceIntervalDeadline(previousDeadlineNs, nowNs, intervalNs) + extraNs;
}

bool TakeDueSpike(int64_t nowNs, int64_t periodNs, int64_t& nextSpikeNs)
{
	if (nowNs < nextSpikeNs) {
		return false;
	}
	do {
		nextSpikeNs += periodNs;
	} while (nextSpikeNs <= nowNs);
	return true;
}

IntervalWaiter::IntervalWaiter(double intervalSec, bool coarse)
	: intervalSec_(intervalSec)
	, coarse_(coarse)
{}

void IntervalWaiter::ExtendNext(int64_t extraNs) { pendingExtraNs_ += extraNs; }

void IntervalWaiter::Wait()
{
	if (intervalSec_ <= 0.0) {
		return;
	}
	const int64_t intervalNs = (int64_t)(intervalSec_ * 1'000'000'000.0);
	const int64_t now = MonotonicNowNs();
	if (!hasDeadline_) {
		nextDeadlineNs_ = now + intervalNs + pendingExtraNs_;
		hasDeadline_ = true;
	} else {
		nextDeadlineNs_ = NextPacingDeadlineNs(nextDeadlineNs_, now, intervalNs, pendingExtraNs_);
	}
	pendingExtraNs_ = 0;

	if (coarse_) {
		SleepUntilMonotonicNs(nextDeadlineNs_);
		return;
	}

	constexpr int64_t kSpinBufferNs = 500'000;
	while (true) {
		const int64_t remaining = nextDeadlineNs_ - MonotonicNowNs();
		if (remaining <= 0) {
			break;
		}
		if (remaining > kSpinBufferNs) {
			if (!SleepUntilMonotonicNs(nextDeadlineNs_ - kSpinBufferNs)) {
				return;
			}
		} else {
			while (MonotonicNowNs() < nextDeadlineNs_) {
			}
			break;
		}
	}
}
} // namespace pmon::lin::pb2
