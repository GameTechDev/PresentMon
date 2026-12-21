// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/sys/ForkGeneration.h>

#include <pthread.h>

#include <atomic>

namespace pmon::lin::util::sys {
namespace {
std::atomic<uint32_t> gForkGeneration{0};

void OnForkChild_() { gForkGeneration.fetch_add(1, std::memory_order_relaxed); }
} // namespace

uint32_t CurrentForkGeneration()
{
	// Every connection owner calls this before connecting, so the handler is in place before any fork that
	// could duplicate a connection.
	static const bool registered = pthread_atfork(nullptr, nullptr, &OnForkChild_) == 0;
	(void)registered;
	return gForkGeneration.load(std::memory_order_relaxed);
}
} // namespace pmon::lin::util::sys
