// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/IntervalWaiter.h>

#include <CommonUtilities/MonotonicClock.h>

#include <cerrno>
#include <chrono>
#include <ctime>
#include <format>
#include <stdexcept>
#include <thread>

namespace pmon::lin::pb2 {
using util::MonotonicNowNs;

int64_t AdvanceIntervalDeadline(int64_t previousDeadlineNs, int64_t nowNs, int64_t intervalNs)
{
	const int64_t nextDeadlineNs = previousDeadlineNs + intervalNs;
	if (nowNs - nextDeadlineNs >= intervalNs) {
		return nowNs;
	}
	return nextDeadlineNs;
}

IntervalWaiter::IntervalWaiter(double intervalSec, bool coarse)
	: intervalSec_(intervalSec)
	, coarse_(coarse)
{}

void IntervalWaiter::Wait()
{
	if (intervalSec_ <= 0.0) {
		return;
	}
	const int64_t intervalNs = (int64_t)(intervalSec_ * 1'000'000'000.0);
	const int64_t now = MonotonicNowNs();
	if (!hasDeadline_) {
		nextDeadlineNs_ = now + intervalNs;
		hasDeadline_ = true;
	} else {
		nextDeadlineNs_ = AdvanceIntervalDeadline(nextDeadlineNs_, now, intervalNs);
	}

	if (coarse_) {
		const int64_t remaining = nextDeadlineNs_ - MonotonicNowNs();
		if (remaining > 0) {
			std::this_thread::sleep_for(std::chrono::nanoseconds(remaining));
		}
		return;
	}

	constexpr int64_t kSpinBufferNs = 500'000;
	while (true) {
		const int64_t remaining = nextDeadlineNs_ - MonotonicNowNs();
		if (remaining <= 0) {
			break;
		}
		if (remaining > kSpinBufferNs) {
			const int64_t sleepDeadlineNs = nextDeadlineNs_ - kSpinBufferNs;
			timespec ts{};
			ts.tv_sec = sleepDeadlineNs / 1'000'000'000;
			ts.tv_nsec = sleepDeadlineNs % 1'000'000'000;
			int sleepError = 0;
			while ((sleepError = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr)) == EINTR) {
			}
			if (sleepError != 0) {
				throw std::runtime_error(std::format("clock_nanosleep failed: error={}", sleepError));
			}
		} else {
			while (MonotonicNowNs() < nextDeadlineNs_) {
			}
			break;
		}
	}
}
} // namespace pmon::lin::pb2
