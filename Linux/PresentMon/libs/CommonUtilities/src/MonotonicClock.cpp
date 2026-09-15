// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/MonotonicClock.h>

#include <bits/time.h>
#include <cstdint>
#include <ctime>
#include <time.h>

namespace pmon::lin::util {
int64_t MonotonicNowNs()
{
	timespec ts{};
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000LL + static_cast<int64_t>(ts.tv_nsec);
}
} // namespace pmon::lin::util
