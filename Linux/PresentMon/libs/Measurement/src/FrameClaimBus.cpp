// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/FrameClaim.h>

#include <algorithm>

namespace pmon::lin::msr {
void FrameClaimBus::AddListener(IFrameClaimListener& listener)
{
	const std::lock_guard lock(mutex_);
	if (std::ranges::find(listeners_, &listener) == listeners_.end()) {
		listeners_.push_back(&listener);
	}
}

void FrameClaimBus::RemoveListener(IFrameClaimListener& listener)
{
	const std::lock_guard lock(mutex_);
	std::erase(listeners_, &listener);
}

void FrameClaimBus::Publish(const FrameClaim& claim)
{
	const std::lock_guard lock(mutex_);
	for (IFrameClaimListener* listener : listeners_) {
		listener->OnFrameClaimed(claim);
	}
}
} // namespace pmon::lin::msr
